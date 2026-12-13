# Universal Automation Lanes

Added in engine version 4.0.0 and expanded in 4.1.0, the **Universal Automation Lanes** runtime provides sample-accurate, lock-free, continuous parameter ramping without per-tick sub-row unrolling or audio thread allocations.

---

## 1. Architectural Model

Each polyphonic voice contains dedicated, lock-free automation lanes (`AUTO_LANES_PER_VOICE = 8` lanes per voice, indices `0..7`, across `AUTO_MAX_VOICES == VOICE_MAX` = 256 voices in `sk3`):

```
Voice N State
  ├── DSP Oscillators & Filter
  └── Automation Runtime
        ├── Lane 0 ──[ Destination Mask: BEND ]──> Voice Pitch
        ├── Lane 1 ──[ Destination Mask: AMP  ]──> Voice Gain
        ├── Lane 2 ──[ Destination Mask: CUTOFF ]─> Filter Cutoff
        └── Lane 3 ──[ Destination Mask: NOISE ]──> Noise Mix
```

### Core Invariants
1. **Zero Audio-Thread Allocation**: All lane state buffers and step calculations use pre-allocated structures in `synth_t`.
2. **Lock-Free Parameter Handoff**: Ramps update atomically per sample on the audio rendering clock.
3. **Strict Destination Collision Rejection (`AUTO_ERR_DEST_CONFLICT`)**: Two active lanes on the same voice cannot modulate the same parameter destination simultaneously. If an attach conflicts with an active lane's destination mask, it is rejected with an error code rather than causing unpredictable summing.

---

## 2. Destination Targets: Absolute vs. Relative

The automation engine separates **absolute destination targets** (which overwrite base voice parameters) from **relative modulation destinations** (which apply additive/scaling offsets on top of whatever note or volume is currently playing):

### Destination Reference Table

| Target Symbol | Mode | Destination Mask | Target State Field | Behavior & Scale |
| :--- | :---: | :--- | :--- | :--- |
| `pitch` / `freq` | **Absolute** | `SYNTH_DEST_MASK_PITCH` | `sv.freq[v]` | Overwrites oscillator frequency directly in Hz ($>0.0$). |
| `bend` / `pb` | **Relative** | `SYNTH_DEST_MASK_PITCH_BEND` | `sv.freq_bend[v]` | Bipolar relative pitch bend ($-1.0$ to $+1.0$). Tracks played notes without clobbering base pitch. |
| `amp` / `volume` | **Absolute** | `SYNTH_DEST_MASK_AMP` | `sv.user_amp[v]` | Overwrites base voice level in dB ($0\text{ dB}$ full scale, $-90\text{ dB}$ silence). |
| `amp_bend` / `ab` | **Relative** | `SYNTH_DEST_MASK_AMP_BEND` | `sv.amp_bend[v]` | Relative volume offset in dB added to base amplitude. |
| `cutoff` / `filter` | **Absolute** | `SYNTH_DEST_MASK_FILTER_FREQ` | `sv.filter_freq[v]` | Sets filter cutoff frequency in Hz ($10.0$ to $22050.0$). |
| `res` / `q` | **Absolute** | `SYNTH_DEST_MASK_FILTER_RES` | `sv.filter_res[v]` | Sets filter resonance ($0.0$ to $0.999$, $Q \ge 0.5$). |
| `pan` | **Relative** | `SYNTH_DEST_MASK_PAN` | `sv.pan[v]` | Bipolar stereo balance ($-1.0$ Left, $0.0$ Center, $+1.0$ Right). |
| `pwm` | **Absolute** | `SYNTH_DEST_MASK_PWM` | `sv.pulse_width[v]` | Pulse width duty cycle ($0.01$ to $0.99$). |
| `noise_mix` / `nm` | **Absolute** | `SYNTH_DEST_MASK_NOISE_MIX` | `sv.noise_mix[v]` | Intra-voice noise blend ratio ($0.0$ to $1.0$). |
| `delay_send` | **Absolute** | `SYNTH_DEST_MASK_DELAY_SEND` | `sv.delay_send[v]` | Send level to delay bus ($0.0$ to $1.0$). |

> [!TIP]
> **Why Relative Modulation Matters**:
> Directly automating `pitch` forces the voice to a fixed Hz frequency, which clobbers notes triggered via keyboard or external sequencers. Automating `bend` applies a smooth pitch envelope or vibrato relative to *any* note played on that voice:
> ```forth
> # Relative pitch dive envelope that preserves base note pitch:
> auto! 100 [ ramp bend 0.5 in 0.05, ramp bend 0 in 0.05, sustain, ramp bend -0.5 in 0.2 ]
> ```

---

## 3. Automation Command Reference

Automation commands follow the canonical Skode form: `skode_atom arg0 arg1 ... argn (array) [string]`

### `auto!` — Define an Automation Profile
```forth
auto! <def_id> [ <dsl_statement>, ... ]
```
- `<def_id>`: Unique integer identifier (e.g. `100`, `101`).
- `[ ... ]`: Bracketed DSL string containing sequential timeline instructions.

*Example*:
```forth
# Define profile 100 as a linear pitch bend to +2.0 semitones over 150 ms (0.15s)
auto! 100 [ ramp bend 2.0 in 0.15 ]

# Define profile 101 as an exponential volume slide to -12 dB over 200 ms (0.2s)
auto! 101 [ ramp amp -12 in 0.2 exp ]
```

---

### `aa` — Attach Definition to Lane
```forth
aa <lane_idx> <def_id>
```
Attaches profile `<def_id>` to `<lane_idx>` (0–3) on the active voice.
> [!IMPORTANT]
> When sequencing or following voice selectors, use `;` to isolate expressions and clear the operand stack.

*Example*:
```forth
v0 ; aa 0 100 ; aa 1 101
```

---

### `as` — Start Lane Execution
```forth
as <lane_idx>
```
Starts timeline execution on `<lane_idx>`.

*Example*:
```forth
v0 ; as 0
```

---

### `ap`, `ad`, `av`, `al?` — Control & Diagnostics

- **`ap` (Stop / Pause)**: `ap <lane_idx>` stops lane execution.
- **`ad` (Detach)**: `ad <lane_idx>` detaches the profile and frees the lane.
- **`av` (Set Parameter)**: `av <lane_idx> <param_idx> <val>` sets a live definition parameter.
- **`al?` (Query Lane Status)**: `al? <lane_idx>` prints detailed lane diagnostics (active definition, destination mask, progress, running state).

---

## 4. Formal Timeline DSL Grammar

The bracketed text passed to `auto!` is parsed by the C timeline compiler in [`src/automation-def.c`](file:///home/stewartj/book/sk3/src/automation-def.c). Statements are separated by spaces, commas, or semicolons.

### EBNF Grammar

```ebnf
AutoDefinition   ::= "["? StatementList "]"?
StatementList    ::= Statement ( ( " " | "\t" | "\r" | "\n" | "," | ";" )+ Statement )*

Statement        ::= ParamStmt
                   | SetStmt
                   | RampStmt
                   | WaitStmt
                   | TrigStmt
                   | ReleaseStmt
                   | SustainStmt
                   | AdsrStmt
                   | LfoStmt
                   | LoopStmt
                   | EndStmt

(* Declarations & Direct State *)
ParamStmt        ::= "param" ParamName DefaultValue ( MinValue MaxValue )?
SetStmt          ::= "set" Destination Operand

(* Transitions & Interpolation *)
RampStmt         ::= "ramp" Destination TargetValue ( "in" )? DurationSec ( CurveType )?
WaitStmt         ::= "wait" DurationSec

(* Voice Envelope & Gate Integration *)
TrigStmt         ::= ( "trig" | "trigger" ) ( Velocity )?
ReleaseStmt      ::= "release" | "rel"
SustainStmt      ::= "sustain" | "sus"

(* High-Level Envelope & Modulation Generators *)
AdsrStmt         ::= "adsr" Destination ( StandardADSR | ExtendedADSR ) ( CurveType )?
StandardADSR     ::= AttackSec DecaySec SustainVal ReleaseSec
ExtendedADSR     ::= StartVal PeakVal AttackSec SustainVal DecaySec EndVal ReleaseSec

LfoStmt          ::= "lfo" Destination RateHz ( CenterVal )? DepthVal ( LfoShape )?

(* Timeline Control *)
LoopStmt         ::= "loop" ( StepIndex )? ( LoopCount )?
EndStmt          ::= "end"

(* Destinations, Curves, and Operands *)
Destination      ::= "pitch" | "freq" | "f"
                   | "bend" | "pitch_bend" | "pb"
                   | "filter" | "cutoff" | "k" | "filter_freq"
                   | "res" | "resonance" | "q" | "filter_res"
                   | "amp" | "volume" | "a" | "level"
                   | "amp_bend" | "ab"
                   | "pan"
                   | "pwm" | "pulse_width"
                   | "cz" | "distortion"
                   | "noise" | "noise_mix" | "nm"
                   | "delay" | "delay_send" | "dsend" | "echo"

CurveType        ::= "linear" | "quad" | "quadratic" | "exp" | "exponential" | "rc" | "log"
LfoShape         ::= "tri" | "triangle" | "sine" | "sin" | "saw" | "sawtooth" | "square" | "sqr"

Operand          ::= FloatLiteral
                   | "p" [0-7]        (* Positional lane parameter *)
                   | Identifier       (* Named parameter declared via param *)
```

### Complete Instruction Catalog

| Instruction | Syntax | Description |
| :--- | :--- | :--- |
| `param` | `param <name> <default> [min max]` | Declares an adjustable live parameter variable (e.g. `param cutoff 1200 50 15000`). |
| `set` | `set <dest> <val>` | Sets destination immediately at the current sample. |
| `ramp` | `ramp <dest> <target> [in] <sec> [curve]` | Interpolates destination to target over duration in seconds (`linear`, `quad`, `exp`). |
| `wait` | `wait <duration_sec>` | Pauses timeline execution on this lane before advancing. |
| `trig` | `trig [velocity]` | Triggers host voice envelope (default velocity = 1.0). |
| `release` | `release` or `rel` | Fires note release on the voice envelope. |
| `sustain` | `sustain` or `sus` | Sets envelope hold point until voice release. |
| `adsr` | `adsr <dest> <att> <dec> <sus> <rel> [curve]` | Generates full envelope generator on target destination. |
| `lfo` | `lfo <dest> <rate_hz> [center] <depth> [shape]` | Generates continuous LFO modulation loop (`tri`, `sine`, `saw`, `square`). |
| `loop` | `loop <step_idx> <count>` | Loops back to step index (`count = 0` is infinite). |
| `end` | `end` | Halts execution and detaches lane. |

---

## 6. Safety, Capacity & Threading Contract (`v5.0.1`)

1. **Zero-Time Loop Protection (`AUTO_MAX_INSTR_PER_SAMPLE = 64`)**:
   - `auto_def_seal()` rejects negative or non-finite constant `RAMP`/`WAIT` durations and rejects backward `LOOP` targets (`target < loop_idx`) unless the loop body contains at least one `WAIT` or `RAMP` with positive constant duration or parameter-driven duration.
   - At runtime, `sk_auto__step_lane()` caps instruction execution at `AUTO_MAX_INSTR_PER_SAMPLE` (`64`) instructions per lane per sample; exceeding the budget stops the runaway lane cleanly without stalling the audio callback and increments `auto_runtime_budget_exhausted_count()`.
2. **Unified Voice & Lane Bounds**:
   - `AUTO_LANES_PER_VOICE` is `8` (valid lane indices `0..7`), shared across `sk_auto.h` and `sk3_env_*` helpers.
   - `AUTO_MAX_VOICES` equals `VOICE_MAX` (`256`), verified by `_Static_assert`, and runtime checks respect the active `synth_config.voice_max` / `s_runtime_voice_count`.
3. **Lock-Free Cross-Thread Lifecycle**:
   - While live audio is active (`auto_runtime_set_audio_active(true)` in `skred_start()`), control-thread lane lifecycle operations (`auto_lane_attach`, `auto_lane_detach`, `auto_lane_start`, `auto_lane_stop`, `auto_lane_release`, `auto_voice_reset`, and `sk3_env_*` updates) enqueue into a bounded lock-free lifecycle ring (`AUTO_LIFECYCLE_QUEUE_CAPACITY = 256`) drained on the audio thread at the start of each block in `auto_runtime_process_updates()`.
   - When live audio is inactive (`skred_stop()` or offline rendering/unit tests), lifecycle calls execute synchronously without taking any audio-thread locks.
