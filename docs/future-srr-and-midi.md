# Future-Facing Notes: `sk3`, SRR, and MIDI

> **Status:** Speculative design notes (not yet implemented).

This document outlines how [`sk3`](https://github.com/octetta/sk3) (Skode + BOP) and [`srr`](https://github.com/octetta/srr) / [`srr_wire`](https://github.com/octetta/srr_wire) could complement each other in a live-performance rig alongside MIDI (`minimidio`).

---

## 1. Where SRR Fits (and Doesn't Fit) in `sk3`

`sk3` already has its own **40-byte / variable-length Binary Opcode Protocol (BOP)** ([reference/bop.md](../reference/bop.md)) and polymorphic TCP server on port `60440` (Skode Forth ASCII, HTTP/1.1, WebSocket).

### Keep BOP on the Hot DSP Path
BOP is purpose-built for lock-free, 60–120 Hz IEEE-754 float modulation streams (`8 + 4*N` bytes, *"silence on success"*). Wrapping individual LFO/filter ticks in a 32-byte SRR header is unnecessary overhead.

### Use SRR for Control-Plane Queries & Unified Rig Wiring
1. **Control-Plane Readback (`REQUEST` / `REPLY` / `ERROR`):**
   - BOP intentionally emits zero replies. Operations that need confirmation, structured readback, or explicit errors—such as `IDENTIFY` (sample rate, voice count, loaded opcodes), `READ_STATE`, `EVAL_SKODE` with syntax/runtime error reporting, or buffer-underrun telemetry—fit `srr_send` / `srr_reply` cleanly.
2. **One Wire Across `sk3` + Hardware Rigs:**
   - In a mixed live setup combining `sk3` (soft synth) with microcontrollers (such as `srr-beam-p1` for Propeller P1 `SIDcog` and `srr-beam-avr` for LEDs/triggers/knobs), a thin `srr_sk3` shim (over `srr_udp` or `srr_ipc`) lets **one** BEAM/LFE/Emacs `SRR.Client` drive `sk3` (`OP_BOP_BATCH` via `srr_pulse` for zero-reply notes/sweeps, `OP_SKODE_EVAL` / `OP_IDENTIFY` via `srr_send`) using the exact same `srr_wire` framing.

---

## 2. SRR and MIDI Collaboration

MIDI 1.0 and SRR solve different problems and pair well together:

- **MIDI** excels at physical controllers (USB-MIDI keyboards, pads, faders) and DAW clock sync, but is 7-bit (`0..127`), unidirectional, and awkward for structured queries or error-checked dumps (SysEx).
- **SRR** excels at arbitrary-precision payloads (floats, 12-bit/16-bit parameters), `CRC-16` integrity, and two-way `REQUEST` / `REPLY` / `ERROR`.

### Promising Combinations
1. **`minimidio` → SRR Bridge:** Let `minimidio` (in Erlang/LFE/Elixir) ingest USB-MIDI controllers and translate NoteOn/CC/PitchBend into `SRR.Client` pulses/requests to `sk3`, `srr-beam-p1`, or `srr-beam-avr`.
2. **SRR as "Clean SysEx":** Use SRR (`REQUEST` / `REPLY` + `CRC-16`) for patch dumps, device `DESCRIBE` capability discovery, calibration, and diagnostics instead of 7-bit-packed MIDI SysEx.
3. **Auto-Mapped MIDI CC / NRPN from SRR `DESCRIBE`:** A self-describing SRR Gateway (`DESCRIBE`) can expose typed parameter ranges (e.g., `cutoff: 0..2047`, `pw: 0..4095`, `res: 0..15`) as 14-bit MIDI NRPN or CC targets automatically.
