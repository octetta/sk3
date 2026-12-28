# Architecture and Invariants

`sk3` is a constraint-driven C99 polyphonic synthesizer and audio engine controlled by an embedded Forth-inspired domain-specific language called **Skode**.

---

## 1. Core Engineering Invariants

The engine adheres to strict systems-programming constraints:

1. **Zero Dynamic Allocation on the Audio Thread**: No calls to `malloc`, `free`, `realloc`, or OS synchronization primitives (e.g. mutexes, condition variables) are permitted within the audio callback path. All state structures, delay lines, event queues, and automation lanes are sized and allocated at startup.
2. **Deterministic Sample-Accurate Timing**: Scheduled events and automation parameter ramps execute with discrete sample precision on the audio thread clock.
3. **Sparse Voice Rendering**: Inactive voices (amplitude at silence or envelope terminated) consume zero DSP rendering cycles. The voice loop skips inactive voices after checking the voice allocation bitmask.
4. **Numeric Opcode Dispatch**: In performance-critical and network paths, text tokens are converted to 16-bit numeric opcodes dispatched via jump tables, bypassing string matching.
5. **Code-Generated Contract Invariance**: Voice state layouts, struct offsets, and opcode dispatch tables are generated directly from declarative `.def` schemas, guaranteeing ABI synchronization across native C, WebAssembly, and Gleam.

---

## 1.5 Four-Layer Kernel Architecture (`v7.0`)

`sk3` is decomposed into four cleanly separated layers enforced by `tools/check_layer_boundaries.py --phase 4`:

1. **Layer 1 — Real-Time DSP Kernel (`libsk3_dsp.a`, `src/skred_dsp.h`):** Standalone multi-instance synthesizer (`synth*`, `automation-runtime.c`, `sk_dsp_grain.c`) with zero dependencies on the sequencer, Skode, networking, or audio drivers. Includes the zero-allocation 4-head Hann OLA granular / Eltro rate-changer and fixed live-input ring buffer (`w7`/`w8`).
2. **Layer 2 — Clock & Event Kernel (`libsk3_clock.a`, `src/skred_clock.h`, `src/skred_bundle.h`):** Sample-accurate block-splitting loop, pattern/scene playback (`seq.c`), lock-free queues (`skqueue.c`), and `SKB1`/`SKBZ` precompiled bundle player (`skred_bundle.c` + `miniz_tinfl.c`).
3. **Layer 3 — Modular Skode VM (`src/skode*.c`, `src/ands.c`):** Wordsets (`dsp`, `seq`, `data`, `system`) register via `skode_register_module`; host/driver headers are excluded from `skode.c`.
4. **Layer 4 — Host & Studio Shell (`src/api.c`, `src/main.c`, `src/seq-arranger.c`, `src/container.c`, `src/http.c`, `src/udp.c`, `src/midi.c`):** Audio backends (`miniaudio`), networking, recording, and `--export-skb` bundle compilation (`skred_bundle_export.c`).

---

## 2. Threading & Concurrency Model

`sk3` separates control-plane execution from the real-time audio thread:

```
[ Control Thread / Network Thread / CLI REPL ]
                       │
             skode_eval() / BOP Parser
                       │
              Lock-Free Event Queue
                 (skqueue_t)
                       │
                       ▼
             [ Real-Time Audio Thread ]
     audio_callback() -> synth_render_frames()
                       │
       ┌───────────────┼───────────────┐
       ▼               ▼               ▼
   Voice Loop      Delay Bus    Automation Lanes
 (Sparse Eval)    (Biquad FX)   (Sample-Accurate)
```

- **Audio Render Thread**: Driven by the audio backend (ALSA, CoreAudio, or WebAudio worklet). Runs `audio_callback()`, pops commands from the lock-free queue (`skqueue_t`), executes pending realtime opcodes, updates automation lanes, and renders interleaved stereo frames.
- **Control / REPL Thread**: Parses Skode script text or command strings, handles Forth dictionary expansion and macro evaluation, and pushes compiled realtime events to the queue.
- **Network Thread**: Single-threaded non-blocking `select()` server that sniffs incoming TCP connections on port 60440 and converts incoming lines or binary frames into commands.

---

## 3. Synthesizer State & Memory Layout

Voice parameters in `synth_t` use a **Struct-of-Arrays (SoA)** memory layout:
- `float f[MAX_VOICES]`: Current oscillator frequency.
- `float a[MAX_VOICES]`: Amplitude level.
- `uint8_t w[MAX_VOICES]`: Active waveform mode (0 = Sine, 1 = Pulse/PWM, 2 = Saw, etc.).
- `float k[MAX_VOICES]`: Filter cutoff frequency.
- `float q[MAX_VOICES]`: Filter resonance.
- `float nm[MAX_VOICES]`: Intra-voice noise mix ratio (0.0 to 1.0).
- `uint8_t ns[MAX_VOICES]`: Intra-voice noise source mode (Game Boy LFSR, pink, white).

This layout maximizes CPU register locality and cache efficiency when batch-processing voices during DSP inner loops.

---

## 4. Code Generation Pipeline

The build system relies on declarative schema definitions under `schema/`:

```
schema/synth/*.def   ──[ tools/mksynth ]──> src/gen/synth_state_gen.h
                                            src/gen/synth_alloc_gen.c
                                            src/gen/test_schema_bounds_gen.c

schema/opcodes/**/*.def ─[ tools/mkopcodes ]─> src/gen/skode_dict_gen.h
                                               src/gen/skred_opcodes_gen.c
                                               reference/REFERENCE.md
```

- **`mksynth`**: Compiles voice and engine fields into C struct layouts, allocation routines, and compile-time boundary invariance checks.
- **`mkopcodes`**: Scans opcode clause definitions, assigns numeric opcode IDs, constructs the static Forth search dictionary, and generates reference documentation.

---

## 5. Maintainer Map: "If You Need to Change X, Open File Y"

When returning to the codebase cold, start here instead of grepping blind:

| Area / Task | Source of Truth | Notes |
|---|---|---|
| Add or change a Skode word or alias | `schema/opcodes/**/*.def` then run `make gen` | All words register declaratively here. Complex C bodies live in `skode_exec_*` helpers inside `src/skode-words-{dsp,seq,data,system}.c`. |
| Change opcode codegen or help output | `tools/mkopcodes.c` | Emits `src/gen/skode_dict_gen.h`, `src/gen/skred_opcodes_gen.c`, `src/gen/skode-doc.inc`, and `reference/REFERENCE.md`. |
| Change Forth dictionary or runtime `alias` | `src/skode-dict.c`, `src/skode.c` | `skode_vocab_t` supports parent-linked scopes (global + per-container). |
| Change pattern/macro compile-time relocation | `src/skode-event.c` | Compiles `[...]` step/macro strings into opcodes and translates virtual IDs at compile time. |
| Change DSP voices, filters, delay, or master limiter | `schema/synth/*.def`, `src/synth.c`, `src/synth-stages.h` | `synth()` renders frames; `synth_master_limiter_*` guards master output (enabled by default in `src/main.c`, off in raw `synth_init()` for A/B tests). |
| Change sequencer, patterns, scenes, or Song conductor | `src/seq.c`, `src/seq.h` | Lock-free pattern snapshots for audio thread (`do_pattern`); global + `_ctr` per-container scene banks; global Song conductor. |
| Change container isolation, ownership, or transactional load | `src/container.h`, `src/container.c`, `src/skode-loader.c` | Single module owns all virtual-to-physical maps (`v_map`, `p_map`, `w_map`, `auto_map`, `evt_map`, `pg_map`, `pp_map`, delay/track claims, `#!ctr` manifest). |
| Change polyphony groups & voice pools | `src/polyphony.c`, `src/polyphony.h` | Global & container-scoped groups/pools (`SKRED_POLY_GROUP_MAX` / `POOL_MAX` = 32). |
| Change automation definitions & runtime lanes | `src/automation-def.c`, `src/automation-runtime.c` | Parameterized `auto!` defs and sample-accurate `aa` lanes. |
| Change control events or MIDI routing/bindings | `src/control-events.c`, `src/midi.c` | Tagged with `(container_id, container_gen)` so `ctr_free` cleans up cleanly. |
| Change C / WASM embedding API | `src/api.h`, `src/api.c`, `src/skred_dsp.h`, `src/skred_clock.h`, `src/skred_player_wasm.c`, `wasm/mkwasm` | Exposes `libsk3_dsp`, `libsk3_clock`, `skred_bundle`, `skred_container_*`, `skred_song_*`, and `skred_player.wasm` (`wasm/player-card.html`). |
| Change `SKB1`/`SKBZ` bundle format | `src/skred_bundle.h`, `src/skred_bundle.c`, `src/skred_bundle_export.c` | Compressed precompiled synth/song bundles (`--export-skb`, `sk3 <file.skb>`). |
| Validate layer boundaries | `tools/check_layer_boundaries.py` | Enforces Layer 1/2/3 include & symbol isolation (`--phase 4`). |
| Add or run unit tests | `tests/container_tests.c`, `tests/skode_state_tests.c`, `tests/ab_patch_tests.c`, `CMakeLists.txt` | Container isolation & Phase E API live in `tests/container_tests.c`; legacy audio bit-exactness lives in `tests/ab_patch_tests.c`. |

---

## 6. Container Architecture in One Paragraph

`sk3` lets multiple independent instruments/racks (containers `0..15`) run side-by-side inside one engine without colliding on voices, patterns, user wavetables (`w >= 100`), `$N`/`&N` registers, scenes, `auto!` defs, `e>` macros, polyphony pools, MIDI/control bindings, or delay buses. All isolation is centralized in `src/container.c` using one uniform rule: **when `ctx->container_id < 0` (legacy/global mode), every `sk_container_xlat_*()` call is a direct pass-through**; when `ctx->container_id >= 0`, virtual IDs translate through that container's ownership tables and `ctr_free` atomically reclaims every resource while incrementing the container's generation counter to invalidate stale handles. See [CONTAINER_ARCHITECTURE.md](design-notes/CONTAINER_ARCHITECTURE.md) for the full design spec and [STARTER_20.md](STARTER_20.md) for the user-facing command subset.

---

## 7. What is Solid vs. What is Still Evolving

### Solid & Production-Tested
- Core additive, wavetable, and PolyBLEP oscillator generation (`w0`–`w4`).
- Intra-voice noise generator (`nm`, `ns`, `nt`) with NES and Game Boy LFSR emulation.
- State-variable resonant filter with analog saturation drive (`k`, `q`, `m`, `jd`).
- Master safety limiter (`limit`/`limiter`) with NaN/Inf guard and zero-sample peak catch.
- Universal Automation Lanes (`auto!`, `aa`, `as`, `ap`, `ad`, `av`) with destination collision protection.
- Modular Container Architecture (`ctr!`, `ctr/load`, per-container scenes, global Song conductor, C/WASM inspect & edit-apply API).
- Schema compiler pipeline (`mksynth`, `mkopcodes`) and automated invariance test harness.
- Polymorphic TCP/HTTP/WebSocket listener and 40-byte Binary Opcode Protocol (BOP).

### Evolving / Secondary
- Physical modeling toolkit (`src/sk_dsp.h` waveguides and formant models): fully functional in DSP tests and standalone demos, but exposed primarily through raw sample rendering DSL.
- Ephemeral clipboard sharing (`/share`, `/load`): depends on external pastebin service availability.
- Voice-pool allocator (`polyphony.c`): functional for standard voice stealing and container-isolated pools; advanced multi-timbral dynamic split configurations continue to be refined.
