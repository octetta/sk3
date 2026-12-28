# SK3 Architecture Guide

This document captures the core structural contracts of `sk3` and `skred-web` in one place—specifically the invariants that matter when debugging, embedding, or evolving the engine offline.

All diagrams below use `pikchr` (`src/vendor/pikchr/pikchr.c`, built via `make tools/pikchr`). The DSP render pipeline diagram is generated directly from `schema/pipeline/*.def` via `make topology-pikchr` ([pipeline-pikchr.svg](../reference/pipeline-pikchr.svg)).

---

## 1. Audio Thread vs. Control Thread & `skqueue`

The audio callback (`skred_api_internal_synth_process` → `skred_clock_process_block_host`) must remain **deterministic and allocation-free**: no `malloc`/`free`, no `fopen`, no blocking mutexes.

```pikchr
scale = 0.85
right
C: box "Control / REPL / UI" "(skode_consume, api_*)" wid 2.1 ht 0.8 fill 0xf0f9ff rad 0.06
arrow "push" "lock-free" wid 1.0
Q: box "skqueue" "(sorted ring)" wid 1.3 ht 0.8 fill 0xfefce8 rad 0.06
arrow "drain" "per block" wid 1.0
A: box "Audio Callback" "(sk3_clock + sk3_dsp)" wid 2.1 ht 0.8 fill 0xf0fdf4 rad 0.06
down
move 0.25 from A.s
S: box "Control Event Ring" "(skred_control_event_t)" wid 2.1 ht 0.65 fill 0xfdf4ff rad 0.06 at A.s + (0, -0.75)
arrow from A.s to S.n "emit" ljust
arrow from S.w to C.s "poll / dispatch" rjust
```

- **Control → Audio:** Parameter changes, pattern step edits (published via `seq_published` atomic snapshot pointers), and scheduled events cross over `skqueue` or atomic fields.
- **Audio → Control:** Voice triggers/releases, pattern steps, and cues are emitted via `skred_event_sink_t` (`g_api_dsp_event_sink`) into the lock-free `skred_control_event_t` ring in `src/api_control.c`.
- **OS Device Boundary:** `src/api_audio.c` isolates all `miniaudio` `ma_context`/`ma_device` code from the pure headless/embeddable engine in `src/api.c`.

---

## 2. `skode` Outer Interpreter → `opcode_event_t` / BOP Inner VM

Like eForth, `skode` separates **text parsing/compilation** from **real-time execution**:

```pikchr
scale = 0.85
right
T: box "Skode Text" "(REPL / .sk / GUI)" wid 1.7 ht 0.75 fill 0xf8fafc rad 0.06
arrow "tokenize" "& consts" wid 0.95
L: box "ands.c" "(macros + stack)" wid 1.6 ht 0.75 fill 0xf0f9ff rad 0.06
arrow "lookup" wid 0.8
D: box "skode-dict.c" "(skode_word_t)" wid 1.7 ht 0.75 fill 0xfefce8 rad 0.06
down
arrow from D.s "immediate" ljust
I: box "word_exec_*" "(control thread)" wid 1.7 ht 0.65 fill 0xfff7ed rad 0.06 at D.s + (0, -0.65)
right
arrow from D.e "compile" "opcode_event_t" wid 1.15
V: box "skode-opcode-exec.c" "(RT inner VM)" wid 2.0 ht 0.75 fill 0xf0fdf4 rad 0.06
```

- **Single source of truth:** `schema/opcodes/**/*.def` is compiled by `tools/mkopcodes` into `src/gen/skode_dict_gen.h`, `src/gen/skred_opcodes_gen.c`, `src/gen/skode-doc.inc`, and `reference/REFERENCE.md`.
- **Named constants (`src/ands.c`):** Uppercase constants (`ON`, `OFF`, `ALL`, `LP`, `AMP`, `SIN`, `LEFT`, `CENTER`, `RIGHT`, `PI`, `TAU`) resolve to numbers at tokenize time without colliding with lowercase voice atoms (`on`, `off`).
- **Binary Opcode Protocol (BOP):** External or low-latency clients can bypass text parsing completely via `skred_dispatch_opcode` / `skred_dispatch_msg` / `skred_dispatch_batch`.

---

## 3. State Ownership, Containers & `.skb` Cartridges

```pikchr
scale = 0.85
right
E: box "skred_global_engine" "(sv, sw, poly, scope)" wid 2.1 ht 0.8 fill 0xf0fdf4 rad 0.06
move 0.35
Q: box "skred_global_seq" "(patterns, scenes)" wid 2.0 ht 0.8 fill 0xfefce8 rad 0.06
move 0.35
C: box "container.c" "(virtual ID -> slot)" wid 2.0 ht 0.8 fill 0xf0f9ff rad 0.06
down
arrow from E.s "skred_bundle_export" rjust
B: box ".skb Cartridge" "(waves + bytecode)" wid 2.1 ht 0.65 fill 0xfdf4ff rad 0.06 at Q.s + (0, -0.75)
right
arrow from B.e "boot" wid 0.7
P: box "sk3_machine_player" "(standalone VM)" wid 2.0 ht 0.65 fill 0xf8fafc rad 0.06
```

- **Engine & Sequencer State:** `synth-state.h` (`skred_global_engine`) and `seq.h` (`skred_global_seq`) hold the SoA voice/wave tables and pattern/scene tables. (`schema/synth/*.def` generates `src/gen/synth_state_gen.h`, `synth_alloc_gen.c`, `synth_voice_ops_gen.c`, and `test_schema_bounds_gen.c`.)
- **Portable `.skb` VM:** `sk3_machine_player` (`skred_player.wasm`) executes compiled `.skb` cartridges with identical `sk3_dsp` and `sk3_clock` semantics and no parser or OS dependencies.
- **Lossless `GS>` Snapshots:** `skode-diagnostics.c` emits `auto!` definitions *before* `voice_show_all`, and `pattern_show` emits `yl <len>` so `GS> -> reset -1 -> GS<` round-trips cleanly (verified by `test_session_full_roundtrip_invariance`).

---

## 4. `skred-web` Context Isolation (`repl_ctx` vs `ui_ctx`)

```pikchr
scale = 0.85
right
R: box "REPL Terminal" "(sendSkredCommand)" wid 1.9 ht 0.7 fill 0xf8fafc rad 0.06
arrow "cmd" wid 0.8
W: box "AudioWorklet" "skred_worklet_processor" wid 2.2 ht 0.7 fill 0xfefce8 rad 0.06
arrow "_skred_command" wid 1.15
CR: box "repl_ctx (w)" "(persistent cursor)" wid 1.9 ht 0.7 fill 0xf0f9ff rad 0.06

down
U: box "GUI Panels / Sliders" "(sendSkredUiCommand)" wid 1.9 ht 0.7 fill 0xf8fafc rad 0.06 at R.s + (0, -0.7)
right
arrow from U.e "ui_cmd" wid 0.8
box same invisible at W.s + (0, -0.7)
arrow from W.s to last.n dashed
CU: box "ui_ctx (ui_w)" "(isolated cursor)" wid 1.9 ht 0.7 fill 0xf0fdf4 rad 0.06 at CR.s + (0, -0.7)
arrow from U.e to CU.w "_skred_ui_command"

down
VI: box "Voice Inspector" "(requestVoiceStatusSilent)" wid 2.1 ht 0.65 fill 0xfdf4ff rad 0.06 at U.s + (0, -0.65)
right
arrow from VI.e "voice_status" wid 1.0
VS: box "skred_voice_status(v)" "(read-only, no REPL log)" wid 2.3 ht 0.65 fill 0xfdf4ff rad 0.06 at CU.s + (-0.2, -0.65)
```

- **No cursor battle:** Typing `v10` in the REPL moves `w.voice` to `10`; dragging a `v0` slider in the Voice Inspector moves `ui_w.voice` to `0` without ever touching `w.voice`.
- **No REPL log spam:** Background Voice Inspector sync queries `skred_voice_status(v)` directly and updates the UI via `type: "voice_status"`, never printing unsolicited lines to the REPL.

---

## 5. Polyphony Groups, Pools & Voice Graphs (`src/polyphony.c`)

```pikchr
scale = 0.85
right
G: box "poly_group_t" "(source, width, root_offset)" wid 2.1 ht 0.75 fill 0xf0f9ff rad 0.06
arrow "materialize" "count copies" wid 1.1
P: box "poly_pool_t" "(base, policy, mode, held[])" wid 2.1 ht 0.75 fill 0xfefce8 rad 0.06
arrow "clone_instance" "remap links" wid 1.1
V: box "Physical Voices" "(root + mod/link slaves)" wid 2.0 ht 0.75 fill 0xf0fdf4 rad 0.06
```

- **State ownership:** `poly_group` and `poly_pool` live inside `skred_engine_t` (`eng->poly_group`, `eng->poly_pool`) and are manipulated via `skred_poly_*_ctx(eng, ...)`.
- **Internal link remapping:** When a multi-voice group (`width > 1`) is cloned to `dest_base`, `remap_dependencies` translates intra-group `link_midi`, `link_velo`, `link_sync`, `amp_mod_osc`, `freq_mod_osc`, `cz_mod_osc`, `ring_osc`, and `pwm_mod_osc` relative to `dest_base` while leaving external modulation sources intact.
- **Steal & mono policies:** `choose_instance` supports `RELEASE_OLDEST`, `OLDEST`, `ROUND_ROBIN`, `QUIETEST`, and `NONE`; mono mode tracks `held[]` with `LAST`/`HIGH`/`LOW`/`FIRST` priority and `RETRIGGER`/`LEGATO` articulation.

---

## 6. Automation Runtime & Target Routing (`src/automation-runtime.c`)

```pikchr
scale = 0.85
right
D: box "auto_def_t" "(ADSR / MENV / LFO)" wid 1.8 ht 0.7 fill 0xf8fafc rad 0.06
arrow "attach" wid 0.75
L: box "Voice Lane" "(0..4 built-in, 5+ extra)" wid 2.0 ht 0.7 fill 0xfefce8 rad 0.06
arrow "sk3_auto_apply_dest" wid 1.25
S: box "SK_ENG_SV(eng)" "(amp/filter/freq/cz/pwm)" wid 2.1 ht 0.7 fill 0xf0fdf4 rad 0.06
```

- **Built-in vs. extra lanes:** Lanes `0..4` correspond to `AMP_ENV`, `FILTER_ENV`, `FREQ_ENV`, `CZ_ENV`, and `PWM_ENV`; higher lanes carry arbitrary `auto!` definitions attached to voices.
- **Callback isolation:** `sk3_auto_get_dest`, `sk3_auto_apply_dest`, `sk3_auto_sample_rate`, and `sk3_auto_sample_count` accept `void *user` (`skred_engine_t *eng`), reading/writing `SK_ENG_SV(eng)` without touching legacy global macros.

---

## 7. Compiled `.skb` Cartridge Format (`src/skred_bundle.c`, `src/skred_bundle_export.c`)

```pikchr
scale = 0.85
right
E: box "skred_bundle_export_file_ctx" "(eng, sq)" wid 2.2 ht 0.75 fill 0xf0f9ff rad 0.06
arrow "serialize" wid 0.85
B: box "SKB1 Binary" "(waves, patches, patterns, scenes, fx)" wid 2.6 ht 0.75 fill 0xfefce8 rad 0.06
arrow "skred_bundle_load_ex" wid 1.25
P: box "skred_bundle_player_t" "(sk3_dsp + sk3_clock)" wid 2.0 ht 0.75 fill 0xf0fdf4 rad 0.06
```

- **Self-contained playback:** `skred_bundle_export_file_ctx(eng, sq, path, initial_scene)` snapshots active waves, `voice_patch_t`, FX bus settings, patterns, and scenes into an `SKB1` byte stream that `sk3_machine_player` (`skred_player.wasm`) executes without `skode` text parsing or OS audio drivers.
