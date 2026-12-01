# sk3 v4.2.0 Investigation & Enhancement Plan: SID/Chiptune Compression & Scene Playback

This document captures the `sk3` (v4.1.1) issues and language/engine enhancements discovered while integrating `sid-to-skode` with `scene_*` and `auto!` features, along with strict memory and CPU guardrails to ensure zero regressions in the general case.

---

## Guardrails (Non-Negotiable Constraints)

Before changing any data structures or DSP paths, enforce these invariants:

1. **Zero audio-thread allocations**: All pattern, scene, and automation storage must be allocated/resolved during script load (`/ls` / command parse), never inside `_skred_process_stereo`.
2. **`O(1)` per-tick / per-sample dispatch**: No linear scans over pattern tables or unbounded call stacks during audio rendering.
3. **Clean reclamation on reset**: `Y-1` / `S-1` / reloading a script must release all scene, pattern, and automation state back to baseline.
4. **Zero baseline regression**: Monolithic scripts and small scene scripts must not pay significant extra RAM or CPU.

---

## Phase 1: Fix Existing `scene_*` Limits & Bugs (Lowest Risk, Highest ROI)

### 1.1 `scene_chain` 16-step timing mismatch
- **Observed behavior**: The first scene plays its full pattern length, but every chained scene after that advances every **16 steps**, regardless of the lane pattern length (`yl`).
- **Investigate**: Trace why chained scenes advance every 16 steps and whether the scene scheduler hardcodes a 16-step counter or ignores `yl`.
- **Proposed fix**: Derive scene duration from the active scene's lane length (e.g. lane 0's `yl` or an explicit optional scene length) using the same `O(1)` step counter comparison.
- **General-case impact**: Zero extra memory; same `O(1)` integer check per tick.
- **Repro / Test**: Chain two scenes with `yl 32` and `yl 64`; verify `t=9` step events and scene transitions occur at steps `32` and `96`.

### 1.2 `scene_define` pattern-ID cap (`255`)
- **Observed behavior**: Pattern IDs `<= 200` work in `scene_define`, while `300` is silently ignored (cap at `255`). At 16 or 32 steps/measure, full-length C64 tunes (e.g. `commando.sid`) exceed 255 unique patterns and are forced to fall back to monolithic output.
- **Investigate**: Locate where pattern IDs `> 255` are dropped in `scene_define` (likely a `uint8_t` field or fixed 256-entry lookup).
- **Proposed fix**: Widen scene lane pattern IDs to `uint16_t` (supporting e.g. `0..4095`, or a dynamic sparse table sized at load time).
  - *Memory guardrail*: Do **not** pre-allocate 4,096 full pattern structs statically. Keep pattern storage sparse/lazy (only allocate slots for patterns actually defined with `y<id>`). Adding 1 byte per lane in `scene_define` (8 bytes/scene) is negligible.
- **Repro / Test**: Define patterns `0..300`, reference pattern `300` in `scene_define`, verify playback works and `Y-1` frees all allocated patterns cleanly.

### 1.3 `scene_pause` / `scene_resume` (`pause` / `resume`)
- **Observed behavior**: `pause;` / `resume;` (aliases for `scene_pause` / `scene_resume`) pause playback, but `resume;` does not restart scene advancement, whereas `Z2 O` / `Z3` works.
- **Investigate**: Compare `pause`/`resume` state transitions against `Z2 O` / `Z3` to see why `resume` fails to restart scene advancement.
- **Repro / Test**: Start `0 scene_now`, render blocks, send `pause`, assert 0 step ticks, send `resume`, assert step ticks and audio continue from the paused step.

---

## Phase 2: Parameterized & Multi-Target `auto!` Lanes

### 2.1 Reusable / parameterized `auto!` profiles
- **Observed behavior**: Each `[ ramp cutoff <end_hz> in <dur> exp ] <id> auto!` hardcodes its target frequency and duration. On `delta.sid`, emitting `2,026` distinct `auto!` definitions made the script **+2.8% larger** (`478 KB → 492 KB`).
- **Investigate**: Check how `auto!` stores ramp definitions and how `as` starts them on a voice. Evaluate allowing target value and/or duration to be passed at `as` trigger time (or a compact inline voice ramp), so 1–4 shared profiles replace thousands of definitions.
- **Memory & CPU guardrail**:
  - Keep a fixed, small number of active automation slots per voice (bounded by `MAX_VOICES * SLOTS_PER_VOICE`).
  - `as` only writes parameters into the voice's pre-allocated interpolator struct (`O(1)`).

### 2.2 Extend `ramp` targets to Pulse Width (`c1`) and Pitch (`f`)
- **Observed behavior**: Tunes like `commando.dump` and `great_giana_sisters.dump` had `0` cutoff sweeps, so `--automation` saved `0%`, even though they emit heavy frame-by-frame `c1` (PWM) and `f` (vibrato/slide) updates.
- **Investigate**: Reuse the existing `cutoff` ramp interpolator architecture for `c1` and `f`.
- **CPU guardrail**: Benchmark `_skred_process_stereo` with all 8 voices running simultaneous `cutoff` + `c1` + `f` ramps; verify control-rate vs audio-rate cost stays within budget.

---

## Phase 3: Sub-Pattern Calls & Lane Transpose (Optional, Higher Complexity)

### 3.1 Bounded sub-pattern calls
- **Investigate**: Allow a step to invoke a short reusable sub-pattern (e.g. C64 arpeggio/drum ornament).
- **CPU & Stack Explosion Guardrail**:
  - Reject cyclic references at parse/load time.
  - Enforce a strict fixed call-stack depth (e.g., max depth `2` or `3`) stored inline on the track struct—no dynamic stack allocation, no unbounded recursion in the audio loop.

### 3.2 Per-lane semitone transpose on `scene_define`
- **Investigate**: Allowing a small signed transpose offset per lane in `scene_define` lets transposed basslines/riffs share one pattern ID.
- **CPU guardrail**: Single integer addition at note-on (`O(1)`).

---

## Phase 4: Verification & Regression Benchmark Suite

Run these checks in headless WASM (`_skred_start_headless`) before and after each phase:

1. **Memory & Leak Check**:
   - Measure WASM linear memory / heap high-water mark for:
     - Idle engine + minimal 1-pattern script (baseline).
     - Large monolithic script (`commando.sk`).
     - Scene-heavy script (`commando.sid --scenes` with `yl 32` and `>255` patterns).
     - Automation-heavy script (`delta.sid --automation`).
   - Run 20× load → play → `S-1; Y-1` cycles and assert memory returns to baseline.
2. **Audio-Thread CPU Benchmark**:
   - Time `_skred_process_stereo` over 60 seconds of simulated audio (`48 kHz`, `128`-sample blocks) for all 4 workloads.
   - Gate: `< 1%` CPU regression on monolithic/baseline cases, and no frame-time spikes on scene transitions or `auto!` triggers.
3. **Edge-Case Fuzzing**:
   - Invalid pattern IDs (`-1`, `99999`), empty scenes, self-referential sub-patterns, and rapid `scene_now` / `seek` calls.
