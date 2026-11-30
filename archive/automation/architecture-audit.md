# sk3 Automation Runtime — Architecture Audit & Baseline Specification
**Stage 0 Deliverable**  
**Author:** Antigravity Coding Agent  
**Branch:** `v4.0.0`  
**Base Commit:** `705bd2637589cc2ffe071c5686a4999c52128a72` (Release v3.2.1)  
**Date:** November 28, 2026  

---

## 1. Executive Summary & Verification Baseline

### 1.1 Purpose
This document presents the complete architectural audit of the `sk3` codebase as required by **Stage 0** of `sk3-automation-runtime-agent-implementation-plan-v2.md`. It maps existing command/event dispatch, real-time audio callback mechanics, voice lifecycles, and envelope/modulation subsystems. It establishes the design for a dedicated, sample-accurate, multi-lane automation runtime without altering existing synthesizer behavior or overloading the Binary Opcode Protocol (BOP).

### 1.2 Baseline Environment & Test Results
- **Branch:** `v4.0.0` (branched off `main` at `v3.2.1`).
- **Base Commit Hash:** `705bd2637589cc2ffe071c5686a4999c52128a72`.
- **Working Tree State:** Clean (0 uncommitted changes, 0 untracked files).
- **Toolchain:** GCC 14.2 / Clang 19 / CMake 3.28 / Emscripten 5.0.4.
- **Test Suite Status:** **20/20 tests passed (100%)**, 0 pre-existing failures:
  1. `ands.parser-contract` — PASSED
  2. `ands.append-words` — PASSED
  3. `skode.command-state` — PASSED
  4. `skode.session-archive` — PASSED
  5. `skqueue.concurrent-publication` — PASSED
  6. `audio.command-routing` — PASSED
  7. `synth.hard-sync` — PASSED
  8. `synth.noise-generator` — PASSED
  9. `synth.bandlimited-wavetables` — PASSED
  10. `midi.control-event-bridge` — PASSED
  11. `polyphony.groups-pools-and-graphs` — PASSED
  12. `synth.mksynth-equivalence` — PASSED
  13. `ksynth.array-bridge` — PASSED
  14. `synth.dsp-math` — PASSED
  15. `recording.track-routing` — PASSED
  16. `network.http-post-control` — PASSED
  17. `network.polymorphic-tcp-control` — PASSED
  18. `protocol.binary-opcode-bop` — PASSED
  19. `host.command-processor` — PASSED
  20. `scope.shared-memory-publication` — PASSED

---

## 2. BOP & Event Queue Architecture

### 2.1 Binary Opcode Protocol (BOP) Layout
Defined in [`src/api.h:46-59`](file:///home/stewartj/book/sk3/src/api.h#L46-L59):
```c
#pragma pack(push, 1)
typedef struct {
    uint16_t opcode;    /* 2 bytes: Opcode ID (SKODE_OP_* or discrete opcode ID) */
    int16_t  voice;     /* 2 bytes: Target voice index (0..63) or negative for all/broadcast */
    uint8_t  argc;      /* 1 byte:  Number of float arguments (0..8) */
    uint8_t  flags;     /* 1 byte:  Flags (0x01 = fixed 40-byte record stride) */
    uint16_t reserved;  /* 2 bytes: Alignment padding / reserved */
    float    args[SKRED_OPCODE_MSG_MAX_ARGS]; /* 32 bytes: IEEE 754 32-bit float arguments */
} skred_opcode_msg_t;
#pragma pack(pop)
```
- **Size & Alignment**: Exactly 40 bytes (`sizeof(skred_opcode_msg_t) == 40`), cache-line friendly, packed.
- **Dispatch Path**:
  `skred_dispatch_msg()` $\to$ `skred_dispatch_opcode()` $\to$ `skode_execute_voice_opcode(&event, voice)`.
- **Execution Target**: In [`src/skode-opcode-exec.c:211-470`](file:///home/stewartj/book/sk3/src/skode-opcode-exec.c#L211-L470), it checks `g_skode_realtime_ops[opcode->code]` for generated clauses from `schema/opcodes/` or executes core `SKODE_OP_*` switches (`SKODE_OP_FREQ`, `SKODE_OP_AMP`, `SKODE_OP_FILTER_FREQ`, etc.).

### 2.2 Event Queues: `skqueue`
Defined in [`src/skqueue.h`](file:///home/stewartj/book/sk3/src/skqueue.h) and [`src/skqueue.c`](file:///home/stewartj/book/sk3/src/skqueue.c):
- **Structure**: Dual-stage queue consisting of:
  1. `skqueue_ring_buffer_t incoming`: Lock-free MPSC ring buffer written by external/control threads via `skqueue_put_event()`.
  2. `skqueue_priority_queue_t sorted`: Min-heap ordered by `timestamp` (canonical sample count).
- **Consumption**: The audio callback drains expired events using `skqueue_get_filtered(&seq_q, now, &item)`.
- **Thread Safety**: Real-time safe for single consumer (audio thread) reading while multiple control producers enqueue.

### 2.3 Why BOP Must NOT Become the Automation Timeline Engine
1. **Queue Saturation**: A 1-second 48 kHz ramp would require 48,000 BOP items (1.92 MB of queue memory per lane!).
2. **Sorting Overhead**: Inserting dense per-sample ticks into a min-heap incurs $O(N \log N)$ maintenance, stalling the audio thread.
3. **Loss of Independence**: BOP is global/shared; per-voice parameter state, ramping slopes, and curve equations would lose voice-local locality.
4. **Conclusion**: BOP is retained exclusively for **sparse control** (e.g., `auto_start(lane, def, instance)`, `auto_stop`, and sparse parameter updates). High-density sample-accurate timeline execution belongs entirely in a dedicated, bounded **Lane Runtime**.

---

## 3. Shared Synthesizer Operation Boundary

Currently, voice state changes are split across `skode_execute_voice_opcode`, discrete clause callbacks, and direct manipulations of `sv.*` in [`src/synth-voice.c`](file:///home/stewartj/book/sk3/src/synth-voice.c). 

To allow both BOP and the Automation Runtime to mutate voice parameters identically without duplicating validation or side effects, we define a pure C, real-time safe **Shared Synth Operations Layer** (`synth_op_*`).

### 3.1 Initial Allowlist & Action Table
| Action ID | Name | Destination | Argument Units / Range | Preconditions | Direct Side Effects |
|---|---|---|---|---|---|
| `0` | `synth_op_pitch` | `sv.phase_inc` | Frequency in Hz ($>0.0$, $\le 24000$) | Valid voice | Calculates `phase_inc = f * phase_scale` |
| `1` | `synth_op_amp` | `sv.amp` | Linear gain ($0.0 \dots 4.0$) | Valid voice | Sets `sv.amp[v]` |
| `2` | `synth_op_filter_freq` | `sv.filter_freq` | Cutoff in Hz ($10.0 \dots 22050.0$) | Valid voice | Calls `mmf_set_freq(engine, v, f)` |
| `3` | `synth_op_filter_res` | `sv.filter_res` | Resonance ($0.0 \dots 0.999$) | Valid voice | Calls `mmf_set_res(engine, v, r)` |
| `4` | `synth_op_pan` | `sv.pan` | Bipolar ($-1.0 \dots +1.0$) | Valid voice | Updates `pan_left`, `pan_right` |
| `5` | `synth_op_pwm` | `sv.pulse_width` | Duty cycle ($0.01 \dots 0.99$) | Valid voice | Updates `sv.pulse_width[v]` |
| `6` | `synth_op_cz_distortion`| `sv.cz_distortion`| Distortion amount ($-1.0 \dots 1.0$)| Valid voice, `cz_mode != 0` | Sets `sv.cz_distortion[v]` |
| `7` | `synth_op_trigger` | Voice Gate | Velocity ($0.0 \dots 1.0$) | Valid voice | Triggers envelopes via `envelope_velocity()` |
| `8` | `synth_op_release` | Voice Gate | None | Valid voice | Releases envelopes via `envelope_release()` |

### 3.2 Realtime Constraints
- Every `synth_op_*` function is `static inline` or internal linkage, zero-allocation, lock-free, and bounded to $\mathcal{O}(1)$ execution.
- Invalid input handling: Out-of-bounds or NaN values are clamped or rejected with `-1` without side effects.

---

## 4. Compatibility Audit: `T`, `l`, `L`, `HS`, `G`, `H`

Section 7 of the specification requires empirical tracing of six compatibility-sensitive opcodes to ensure that automation integration does not inadvertently alter their behaviors.

### 4.1 Trace Analysis

#### `T` (`schema/opcodes/env/trigger.def:1-19`)
```c
if (voice < 0 || voice >= synth_config.voice_max) return -1;
envelope_velocity(voice, 1.0f);
for (int i = 0; i < SYNTH_VOICE_LINKS_MAX; i++) {
    if (sv.link_velo[i][voice] >= 0) envelope_velocity(sv.link_velo[i][voice], 1.0f);
}
return 0;
```
- **Behavior**: Fires `envelope_velocity(voice, 1.0f)` immediately.
- **Key Finding**: `T` **completely bypasses** the trigger delay path (`sv.link_trig_samp[voice]`).

#### `l` (`schema/opcodes/voice/velocity.def:1-15`)
```c
if (voice < 0 || voice >= synth_config.voice_max) return -1;
return skode_linked_velocity(voice, args[0], SAMPLE_COUNT_GET());
```
- **Behavior**: Calls `skode_linked_velocity` $\to$ `skode_envelope_velocity` ([`src/skode-opcode-exec.c:4-23`](file:///home/stewartj/book/sk3/src/skode-opcode-exec.c#L4-L23)).
- **Key Finding**: Checks `sv.link_trig_samp[voice]`. If `t > 0`, it enqueues a future event into `queue_event()`! Thus, `l` honors the trigger delay set by `L`, whereas `T` does not.

#### `L` (`schema/opcodes/mod/voice_link_trig.def:1-41`)
- **Behavior**: Configures `sv.link_trig[voice]` (seconds) and `sv.link_trig_samp[voice]` (samples). Passing $\le 0$ or no args resets the delay to `-1.0f` and `0` samples.

#### `HS` (`schema/opcodes/osc/hard_sync.def:1-43`)
- **Behavior**: Configures up to 6 hard-sync master links in `sv.link_sync[i][voice]` and calls `osc_hard_sync_sanitize(voice)`. Hard sync is sub-sample phase accurate in `src/synth-osc.c:230-241`.

#### `G` (`schema/opcodes/mod/voice_link_gate.def:1-91`)
- **Behavior**: Links MIDI note/gate forwarding across up to 6 destination voices via `sv.link_midi[i][voice]`.

#### `H` (`schema/opcodes/mod/voice_link_sync.def:1-91`)
- **Behavior**: Links velocity forwarding across up to 6 destination voices via `sv.link_velo[i][voice]`.

### 4.2 Preservation Guarantees
- The new automation runtime interacts with voice triggering only through documented `synth_op_trigger` / `synth_op_release` calls.
- It does **not** intercept or override `sv.link_midi`, `sv.link_velo`, or `sv.link_sync`.
- The discrepancy between `T` (immediate, no delay) and `l` (honors `L` delay) is preserved exactly as designed.

---

## 5. Multiple Simultaneous Automation Lanes per Voice

### 5.1 Requirement & Sizing
The specification mandates that each voice support at least **4 simultaneous independent automation lanes** (e.g. concurrent pitch envelope, filter sweep, PWM modulation, and volume swell).

- `SK3_AUTO_LANES_PER_VOICE = 4`.
- For `VOICE_MAX_HARD_LIMIT = 256` voices, total runtime lanes = $256 \times 4 = 1,024$.
- Each lane requires approximately 64 bytes of state:
  $$\text{Total Memory} = 1,024 \times 64 \text{ bytes} = 65,536 \text{ bytes (64 KiB)}$$
  This is less than 2.1% of SK3’s ~3.03 MB tracked footprint and requires **zero dynamic allocation**.

### 5.2 Lane Data Structure
```c
typedef enum {
    AUTO_LANE_FREE = 0,
    AUTO_LANE_STARTING,
    AUTO_LANE_RUNNING,
    AUTO_LANE_PAUSED,
    AUTO_LANE_COMPLETED
} auto_lane_state_t;

typedef struct {
    uint8_t  dest_id;          /* Controlled destination (pitch, filter, etc.) */
    float    start_value;      /* Value at start of segment */
    float    target_value;     /* Target value at end of segment */
    uint64_t seg_start_sample; /* Sample count when segment started */
    uint64_t seg_end_sample;   /* Sample count when segment ends */
    uint8_t  curve_type;       /* Linear, exponential, logarithmic */
} auto_active_op_t;

typedef struct {
    const auto_def_t      *def;           /* Pointer to immutable compiled definition */
    auto_instance_t       *instance;      /* Pointer to mutable parameter instance */
    uint32_t               pc;            /* Current instruction index */
    uint64_t               next_sample;   /* Next execution sample epoch */
    uint32_t               voice_gen;     /* Generation of attached voice (stale protection) */
    uint8_t                state;         /* auto_lane_state_t */
    uint8_t                dest_mask;     /* Bitmask of destinations owned by this lane */
    auto_active_op_t       active_op;     /* Currently running ramp/trajectory */
} auto_lane_t;
```

### 5.3 Destination Ownership & Collision Policy
To prevent undefined race conditions between lanes running on the same voice:
- **Policy:** **Strict Destination Exclusivity at Attach Time**.
- When an automation instance is attached to Voice $V$, it declares its controlled destination mask `dest_mask`.
- If any other active lane on Voice $V$ already owns a destination in `dest_mask`, the attach request is **rejected** with `ERR_AUTO_DEST_CONFLICT`.
- This ensures deterministic behavior: no silent overwriting, no reliance on lane iteration order.

### 5.4 Voice Stealing & Lifecycle Invalidation
- When a voice is allocated or stolen by `skred_poly_note()` or `voice_reset()`, the voice generation is incremented (`sv.generation[voice]++`).
- On every sample/block tick, each lane checks:
  ```c
  if (lane->voice_gen != sv.generation[lane->voice]) {
      auto_lane_retire(lane);
      continue;
  }
  ```
- This guarantees that a stolen or recycled voice will never have a stale automation lane writing values into a new musical note.

---

## 6. Canonical Sample Clock & Execution Mechanics

### 6.1 Sample Clock Sourcing
- Canonical Clock: `SAMPLE_COUNT_GET()` returns `atomic_load_uint64(&synth_sample_count)`.
- Incremented monotonically in [`src/synth.c:331`](file:///home/stewartj/book/sk3/src/synth.c#L331):
  `uint64_t callback_sample = SAMPLE_COUNT_ADD(num_frames);`
- Sample epoch is 64-bit integer: at 192 kHz, a `uint64_t` clock will not wrap for **3 million years**.

### 6.2 Render Block Boundary Slicing
In [`src/api.c:1395-1430`](file:///home/stewartj/book/sk3/src/api.c#L1395-L1430), `internal_synth_process` slices audio blocks at sequencer boundaries:
```c
uint64_t block_end = SAMPLE_COUNT_GET() + (uint64_t)frame_count;
int offset = 0;
while (offset < (int)frame_count) {
    uint64_t now = SAMPLE_COUNT_GET();
    uint64_t boundary = 0;
    // seq boundary checking ...
    synth_capture(engine, segment_output, segment_input, segment_frames, ...);
    offset += segment_frames;
}
```
- The Automation Runtime will be evaluated at the start of each segment or on per-sample tick.
- **Next-Event vs. Per-Sample Evaluation**:
  - *Active continuous ramps* (e.g. pitch glide): stepped per-sample in `synth_capture` using incremental deltas (`val += step_delta`).
  - *Sparse discrete instructions* (e.g. set parameter, trigger): evaluated using a `next_sample` epoch check. Inactive lanes are skipped via bitmask in $\mathcal{O}(1)$ time.

---

## 7. Parameterization & Live Updates

### 7.1 Parameter Mutability Classes
1. **Start-Latched**: Evaluated at lane trigger time (e.g. total duration, loop count). Live changes take effect on the *next* trigger.
2. **Live (Scalar)**: Values referenced during trajectory execution (e.g. filter depth, pitch target). Updated atomically at exact sample boundaries.
3. **Structural**: Changes instruction topology; requires compiling a new definition.

### 7.2 Safe Lock-Free Publication
- A dedicated lock-free single-producer single-consumer ring buffer or atomic slot handoff will transfer parameter updates from the control thread to the audio thread.
- Audio thread only reads fully published values. Updates include target `instance_id` and `generation` to protect against stale instance reuse.

---

## 8. Envelope & Modulation Unification Assessment

Section 9 of the specification tasks Stage 0 with assessing whether `sk3` could eventually unify envelopes, LFOs, and automation.

### 8.1 Current Envelope Architecture ([`src/synth-env.c`](file:///home/stewartj/book/sk3/src/synth-env.c))
- `envelope_t` handles 5 voice destinations: amplitude, filter cutoff, pitch/freq, PWM, and CZ phase distortion.
- Supports two modes:
  1. *ADSR Mode*: quadratic attack curve, linear decay, sustain level, linear release.
  2. *Multistage Mode*: up to 16 time/level points with explicit sustain stage index.
- Stepped per-sample via `envelope_step_e()`.

### 8.2 Modulation Architecture ([`src/synth-osc.c`](file:///home/stewartj/book/sk3/src/synth-osc.c), [`src/synth.c`](file:///home/stewartj/book/sk3/src/synth.c))
- Modulation sources are primary oscillators operating as cross-modulators (`sv.freq_mod_osc`, `sv.amp_mod_osc`, `sv.cz_mod_osc`, `sv.ring_osc`, `sv.pan_mod_osc`).
- Modulators produce audio-rate sample values (`sv.sample[m]`) with zero extra scheduling latency.

### 8.3 Unification Assessment
- **Common Control Model**: It is completely feasible to express ADSR and multistage envelope stages as automation trajectory definitions (time, target level, curve type).
- **Specialized DSP Must Remain Specialized**:
  - Audio-rate oscillator FM and ring modulation require sample-by-sample phase accumulation and table lookup; they must **not** be converted into an interpreted automation instruction stream.
  - Envelope anti-aliasing and zero-latency gate response are optimized in `envelope_step_e()`.
- **Recommendation**:
  - In `v4.0.0`, build the Automation Runtime with an envelope-compatible instruction set (stages, curves, sustain stages, release triggers).
  - Do **not** replace existing envelope or modulation engines during the initial milestone.
  - In a future `v4.1.0+` milestone, introduce an opt-in compatibility adapter to test envelope equivalence.

---

## 9. Staged Implementation Roadmap

```mermaid
flowchart TD
    S0["Stage 0: Audit & Baseline<br/>(Complete)"] --> S1["Stage 1: Shared Synth Operations<br/>(Extract synth_op_*)"]
    S1 --> S2["Stage 2: Immutable Definitions<br/>(Bytecode format & compiler)"]
    S2 --> S3["Stage 3: Lane Runtime<br/>(4 lanes/voice, sample clock)"]
    S3 --> S4["Stage 4: Parameter Updates<br/>(Live & start-latched handoff)"]
    S4 --> S5["Stage 5: BOP Integration<br/>(Sparse start/stop & parameter msgs)"]
    S5 --> S6["Stage 6: ANDS Syntax<br/>(Compiler frontend)"]
    S6 --> S7["Stage 7: Hardening & Docs<br/>(Stress tests & benchmarks)"]
```

### Stage 1 Deliverables
1. Extract `src/synth-ops.h` and `src/synth-ops.c` implementing the 9 core operations in §3.1.
2. Route `skode_execute_voice_opcode` through `synth_op_*`.
3. Verify that 100% of existing unit tests pass without behavioral drift.

---

## 10. Open Architectural Decisions for Review

Before beginning Stage 1 implementation, the following decisions are submitted for alignment:

1. **Destination Collision Policy**:
   - *Option A (Recommended)*: **Strict Reject at Attach Time**. If a voice lane attempts to claim a destination already controlled by an active lane on that voice, the attach fails with an explicit error code.
   - *Option B*: **Priority Override**. A newer lane preempts the older lane on that destination, retiring the older lane.
2. **Curve Interpolation Math**:
   - For continuous trajectories (ramps), support Linear ($y = at + b$) and Quadratic/Exponential ($y = t^2$) in the initial runtime. Higher-order bezier curves deferred to future revisions.
3. **Instruction Capacity**:
   - Limit compiled automation definitions to a fixed maximum of 32 instructions and 8 parameters per definition for the initial runtime. This keeps compiled definition blobs small ($\le 256$ bytes) and fully cache-resident.
