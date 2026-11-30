# Universal Automation Lanes

Added in engine version 4.0.0 and expanded in 4.1.0, the **Universal Automation Lanes** runtime provides sample-accurate, lock-free, continuous parameter ramping without per-tick sub-row unrolling or audio thread allocations.

---

## 1. Architectural Model

Each polyphonic voice contains dedicated, lock-free automation lanes (by default 4 lanes per voice):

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
> [ ramp bend 0.5 in 0.05, ramp bend 0 in 0.05, sustain, ramp bend -0.5 in 0.2 ] 100 auto!
> ```

---

## 3. Automation DSL Command Reference

All automation commands operate in the context of the currently scoped voice (`v0`, `v1`, etc.):

### `auto!` — Define an Automation Profile
```forth
[ <dsl_statement>, ... ] <def_id> auto!
```
- `[ ... ]`: Bracketed DSL string containing sequential automation timeline instructions separated by spaces, commas, or semicolons.
- `<def_id>`: Unique integer identifier (e.g. `100`, `101`).

*Example*:
```forth
# Define profile 100 as a linear pitch bend to +2.0 semitones over 150 ms (0.15s)
[ ramp bend 2.0 in 0.15 ] 100 auto!

# Define profile 101 as an exponential volume slide to -12 dB over 200 ms (0.2s)
[ ramp amp -12 in 0.2 exp ] 101 auto!
```

---

### `aa` — Attach Definition to Lane
```forth
; <lane_idx> <def_id> aa
```
Attaches profile `<def_id>` to `<lane_idx>` (0–3) on the active voice.
> [!IMPORTANT]
> Always prefix with `;` to ensure the Forth operand stack is cleared of preceding voice or note tokens.

*Example*:
```forth
v0 ; 0 100 aa ; 1 101 aa
```

---

### `as` — Start Lane Towards Target Value
```forth
; <lane_idx> <target_value> as
```
Starts continuous interpolation from current parameter value to `<target_value>` over the defined profile duration.

*Example*:
```forth
# Glide voice 0 pitch up 7 semitones
v0 ; 0 7.0 as
```

---

### `ap`, `ad`, `av`, `al?` — Control & Diagnostics

- **`ap` (Pause)**: `; <lane_idx> ap` pauses interpolation.
- **`ad` (Detach)**: `; <lane_idx> ad` detaches the profile and frees the lane.
- **`av` (Query Value)**: `; <lane_idx> av` prints current interpolated value.
- **`al?` (Query Lane Status)**: `; <lane_idx> al?` prints detailed lane status (active definition, destination mask, progress, running state).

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

CurveType        ::= "linear" | "quad" | "quadratic" | "exp" | "exponential"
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
