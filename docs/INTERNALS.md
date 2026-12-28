# SK3 Program Narrative & Invariants (v7.4.0)

This document is a literate-style guide to the **core invariants, concurrency contracts, and DSP math** of `sk3`. Rather than duplicating every function signature, it explains *why* the data structures are shaped the way they are and points directly to the authoritative C modules.

---

## 1. Multi-Instance Kernel & Real-Time Thread Contract

`sk3` separates the pure audio/timing kernels from the host shell so that multiple independent synthesizer and sequencer instances can run in the same process—or on separate audio threads—without sharing mutable global state:

- **Layer 1 (`libsk3_dsp.a`):** Owns `skred_dsp_t` ([skred_dsp.h](file:///home/stewartj/book/sk3/src/skred_dsp.h), [skred_dsp.c](file:///home/stewartj/book/sk3/src/skred_dsp.c)), wrapping `skred_engine_t` ([synth-state.h](file:///home/stewartj/book/sk3/src/synth-state.h)): voice SoA arrays (`sv`), wavetables (`sw`), delay buses, chorus (`sk_chorus_state_t`), reverb (`sk_reverb_state_t`), master limiter (`sk_limiter_state_t`), granular state (`sk_grain_engine_state_t`), and per-engine automation runtime (`auto_rt`).
- **Layer 2 (`libsk3_clock.a`):** Owns `skred_clock_t` ([skred_clock.h](file:///home/stewartj/book/sk3/src/skred_clock.h), [skred_clock.c](file:///home/stewartj/book/sk3/src/skred_clock.c)), wrapping `sk_seq_state_t` ([seq.h](file:///home/stewartj/book/sk3/src/seq.h)): per-clock pattern storage (`storage[]`), lock-free published step snapshots (`published[]`), generation counters, tempo/origin state, and scenes.

```pikchr
scale = 0.85
box "Control / UI Thread" "(alloc, parse, compile)" fit
arrow down 0.5 "seq_step_set / skred_dsp_exec_op" ljust
box "Lock-Free Boundary" "atomic snapshot swap" "skqueue / SPSC ring" fit
arrow down 0.5 "audio callback" ljust
CLK: box "Layer 2: skred_clock_t" "block-split loop + seq_ctx" fit
arrow right 0.8 "segment_frames" above
DSP: box "Layer 1: skred_dsp_t" "synth_capture(&dsp->engine)" fit
arrow down 0.5 from DSP.s "interleaved float*" ljust
box "Audio Output / WASM Worklet" fit
```

### Real-Time Invariants
1. **Zero allocations on the audio thread:** `synth_capture()` and `skred_clock_process_block()` never call `malloc`, `realloc`, `free`, or blocking locks (`rt.zero-alloc-audio-thread` verifies this).
2. **Thread-local active bindings:** `s_active_dsp` ([skred_dsp.c](file:///home/stewartj/book/sk3/src/skred_dsp.c)), `s_active_clock` ([skred_clock.c](file:///home/stewartj/book/sk3/src/skred_clock.c)), and `s_active_seq` ([seq.c](file:///home/stewartj/book/sk3/src/seq.c)) are `_Thread_local`, matching `s_tls_auto_rt` in `sk_auto.h`. Two threads rendering separate `skred_dsp_t` / `skred_clock_t` pairs never clobber each other's active pointers.

---

## 2. Sample-Accurate Clock, Block Splitting & Tempo Phase Continuity

Audio callbacks arrive in host buffer sizes (e.g. 128, 512, or 4800 frames), but musical step boundaries can fall on *any* sample inside a block. `skred_clock_process_block()` ([skred_clock.c](file:///home/stewartj/book/sk3/src/skred_clock.c)) avoids callback-quantized jitter by splitting each buffer at the next event or step boundary:

```pikchr
scale = 0.85
B0: box "now" width 0.7 height 0.45
arrow right 0.9 "seg 0" above
B1: box "boundary" width 1.0 height 0.45
arrow right 0.9 "seg 1" above
B2: box "block_end" width 1.0 height 0.45
arrow down 0.35 from B0.s
box "seq_ctx(now)" fit
arrow down 0.35 from B1.s
box "seq_ctx(boundary)" fit
```

### Tempo & Pattern-Step Invariants ([seq.c](file:///home/stewartj/book/sk3/src/seq.c))
- **Master timeline without drift:** Tempo changes do not reset `master_tick`. Instead, `tempo_set_subdivision_locked_ctx()` projects the current sample cursor `now` onto a continuous tick origin `(sample_origin, tick_origin)` so changing BPM mid-song preserves phase continuity:
  - `target_tick = floor(tick_origin + (now - sample_origin) / samples_per_step)`
  - Catch-up is bounded by `SEQ_MAX_CATCHUP_TICKS` (64) so a stalled thread never freezes the audio callback.
- **Per-pattern step derivation:** For pattern `p` with modulo `m = sq->modulo[p]` and length `len = sq->pattern_length[p]`:
  - `ticks_so_far = master_tick / m`
  - `step = ((ticks_so_far - sq->offset[p]) % len + len) % len`
  - Jumping (`-j`) or starting a pattern adjusts `sq->offset[p]` rather than mutating `master_tick`, keeping all running patterns phase-locked.
- **Lock-free pattern publication:** Pattern edits allocate a fresh `seq_step_snapshot_t`, atomically swap `sq->published[p]`, and defer freeing the old snapshot in `seq_retire_buf` until `seq_audio_epoch` advances across the audio thread.

---

## 3. DSP Frame Loop, Hard Sync & TPT State-Variable Filter

`synth_capture()` ([synth.c](file:///home/stewartj/book/sk3/src/synth.c)) runs a block prepass (`@stage voice_active_prepass`) to mark active voices and modulation dependencies (FM, AM, CZ, ring mod, hard-sync masters), then steps frame-by-frame through [synth-stages.h](file:///home/stewartj/book/sk3/src/synth-stages.h):

```pikchr
scale = 0.85
O: box "Oscillator /" "Sample / Grain" fit
arrow right 0.5
F: box "TPT SVF" "Filter" fit
arrow right 0.5
E: box "Amp Env &" "Pan" fit
arrow right 0.5
D: box "Delay / Chorus" "/ Reverb Buses" fit
arrow right 0.5
L: box "Master Vol &" "Soft Clip / Limit" fit
```

### Key Mathematical Invariants
- **PolyBLEP Hard Sync ([synth-osc.c](file:///home/stewartj/book/sk3/src/synth-osc.c)):** When a master oscillator wraps with fractional overshoot `d` in `[0, 1)`, `osc_hard_sync_fire_ctx()` resets each synced slave to `start + d * sinc` and injects a PolyBLEP residual `delta * (d - 0.5 * d^2 - 0.5)` into `sync_blep[v]` so step discontinuities stay bandlimited.
- **TPT State-Variable Filter ([synth-voice.c](file:///home/stewartj/book/sk3/src/synth-voice.c), [synth-filter.c](file:///home/stewartj/book/sk3/src/synth-filter.c)):** `mmf_set_params()` computes `g = tan(pi * f / sr)`, `k = 1 / resonance`, `a1 = 1 / (1 + g * (g + k))`, `a2 = g * a1`, and `mmf_process()` integrates with zero-delay trapezoidal feedback (`ic1eq`, `ic2eq`), remaining unconditionally stable under fast cutoff modulation.
- **Per-Engine FX & Granular Isolation:** Chorus (`4096`-sample stereo ring), Schroeder reverb (`4` combs + `2` allpasses), master limiter, and live/sample granular states (`16384`-sample ring + `4`-head `sk_grain_state_t`) live inside `skred_engine_t` and bypass cleanly when silent.
