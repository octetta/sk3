# SK3 Automation ANDS Syntax & DSL Reference (v4.0.0)

## 1. Overview

Automation in SK3 4.0.0 is controlled through concise ANDS words and an expressive bracketed DSL syntax (`[ ... ]`).

Definitions are compiled and sealed off the audio thread into immutable definitions, then attached to voice lanes for sample-accurate real-time execution.

---

## 2. Command Words

| Command | Alias | Arity | Description | Example |
|:---|:---:|:---:|:---|:---|
| `auto_def` | `auto!` | 1 | Compiles bracketed DSL into registered definition ID | `auto! 1 [ set pitch 440 ]` |
| `auto_attach` | `aa` | 2 | Attaches definition ID to voice lane `<lane> <def_id>` | `aa 0 1` (attach def 1 to lane 0) |
| `auto_start` | `as` | 1 | Starts execution of voice lane immediately `<lane>` | `as 0` |
| `auto_stop` | `ap` | 1 | Stops execution of voice lane `<lane>` | `ap 0` |
| `auto_detach` | `ad` | 1 | Detaches and frees voice lane `<lane>` | `ad 0` |
| `auto_param` | `av` | 3 | Sets parameter value on voice lane `<lane> <param_idx> <val>` | `av 0 0 660` |

---

## 3. Automation DSL Instructions

DSL strings are enclosed within brackets `[ ... ]` and contain sequential commands separated by commas, semicolons, or newlines.

### `param <name> <default> [min max]`
Declares a mutable parameter for the definition.
- Can be referenced as a named variable or via `p0` .. `p7`.
- Example: `param cutoff 1200 50 15000`

### `set <destination> <value>`
Sets a destination immediately at the current sample.
- **Destinations:** `pitch` (or `freq`), `amp`, `filter` (or `cutoff`), `res`, `pan`, `pwm`, `cz`.
- **Values:** Literal float constant (e.g. `440.0`) or parameter reference (e.g. `p0`, `cutoff`).
- Example: `set pitch 220`, `set filter p0`

### `ramp <destination> <target> [in] <duration_sec> [curve]`
Continuously ramps a destination from its current value to `target` over `duration_sec`.
- **Curves:** `linear` (default), `quad` (quadratic), `exp` (exponential).
- Example: `ramp filter 3200 in 0.5 quad`, `ramp pitch 880 0.25 exp`

### `wait <duration_sec>`
Pauses instruction execution on this lane for the specified duration before advancing to the next instruction.
- Example: `wait 0.25`

### `trig [velocity]`
Triggers the host voice note gate and envelope.
- Default velocity is `1.0`.
- Example: `trig 0.8`

### `release` (or `rel`)
Releases the host voice envelope.
- Example: `release`

### `loop <target_step> <count>`
Loops execution back to instruction index `target_step`.
- If `count` is `0`, loops indefinitely.
- Example: `loop 0 0` (infinite loop), `loop 1 4` (repeat 4 times)

### `end`
Explicitly terminates execution on this lane. (Automatically appended if omitted).

---

## 4. Complete Runnable Example (`demo-auto-lanes.sk`)

```skode
# Select voice 0 with pulse waveform
v 0
w 1
q 0.75

# Lane 0: Melodic pitch arpeggiator & glissando
auto! 1 [ param base 110, set pitch base, wait 0.15, set pitch 165, wait 0.15, set pitch 220, wait 0.15, ramp pitch 330 in 0.35 exp, wait 0.35, loop 0 0 ]

# Lane 1: Resonant quadratic filter sweep
auto! 2 [ set filter 350, ramp filter 3200 in 0.45 quad, ramp filter 450 in 0.65 linear, loop 0 0 ]

# Lane 2: PWM sweep
auto! 3 [ set pwm 0.15, ramp pwm 0.85 in 0.5 linear, ramp pwm 0.15 in 0.5 linear, loop 0 0 ]

# Lane 3: Amplitude tremolo & gating
auto! 4 [ set amp 0, wait 0.12, set amp -9, wait 0.08, set amp 0, wait 0.12, ramp amp -18 in 0.25 linear, loop 0 0 ]

# Attach 4 concurrent lanes to voice 0
aa 0 1
aa 1 2
aa 2 3
aa 3 4

# Start all 4 lanes
as 0
as 1
as 2
as 3

# Trigger voice
a 0
l 1
```

Run from shell:
```bash
./build/sk3 demo-auto-lanes.sk
```
