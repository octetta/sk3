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
