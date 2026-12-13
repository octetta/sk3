# Skode Language Guide

**Skode** is a terse, Forth-inspired domain-specific language designed for realtime sound design, livecoding, and machine-generated sequencing.

---

## 1. Mental Model: Canonical Command Form & Voice Scoping

Skode commands strictly follow the canonical form:
```
skode_atom arg0 arg1 ... argn (array) [string]
```

The mental model directly mirrors how an English speaker thinks about sound design:
> **"Voice 0, Frequency 440 (Hz), Amplitude 0 (dB), Trigger Now"** $\rightarrow$ `v0 f440 a0 l1`

Commands begin with the atom (word), followed by its arguments:
- `v 0` (or `v0`): Target voice 0
- `f 440` (or `f440`): Set frequency to 440 Hz
- `a 0` (or `a0`): Set amplitude to 0 dB (full scale / unity gain; e.g. `a -6` for -6 dB, `a -100` for silence)
- `l 1` (or `l1`): Trigger now / note gate (1 = trigger/on, 0 = release/off)
- `w 2` (or `w2`): Select waveform 2 (Sawtooth)
- `n 60` (or `n60`): Set pitch to MIDI note 60 (Middle C)
- `k 1200` (or `k1200`): Set filter cutoff to 1200 Hz
- `q 2.0` (or `q2.0`): Set resonance to 2.0

```forth
# Voice 0: Middle C, saw wave, 0 dB gain, filter cutoff 1200 Hz, resonance 2.0, trigger on:
v0 w2 n60 a0 k1200 q2.0 l1

# Silence / release voice 0:
v0 a-100 l0
```

Whitespace between command letters and their arguments is optional (e.g. `v0 w2 f440 a0 l1` or `v0w2f440a0l1`).

> [!NOTE]
> When piping multiple compound operations or attaching automation lanes, use `;` to explicitly clear the operand stack between expressions.

---

## 2. Core Voice Parameters

| Command | Parameter | Arguments / Units | Idiomatic Example |
| :--- | :--- | :--- | :--- |
| `f` | Frequency | Frequency in Hertz ($>0.0$) | `f440` (or `f440.0`) |
| `n` | Note | MIDI note number ($0$–$127$) | `n60` |
| `a` | Amplitude | Gain in dB ($0\text{ dB}$ = full scale / unity, $-6\text{ dB}$, $-100\text{ dB}$ = silence) | `a0` (or `a-6`) |
| `l` | Gate / Level | Note gate ($1$ = trigger/on, $0$ = release/off) | `l1` |
| `w` | Waveform | Waveform selector index ($0$–$8$) | `w2` (Sawtooth) |
| `k` | Filter Cutoff | Cutoff frequency in Hertz | `k1200` |
| `q` | Resonance | Resonance ($Q \ge 0.5$) | `q2.0` |
| `m` | Filter Mode | Mode index ($0$=Off, $1$=LP, $2$=HP, $3$=BP, $4$=Notch, $6$=LP+BP) | `m1` (Lowpass) |
| `jd` | Filter Drive | Hyperbolic tangent saturation drive | `jd2.5` |
| `p` | Pan | Stereo pan ($-1.0$ = Left, $0.0$ = Center, $+1.0$ = Right) | `p-0.5` |
| `nm` | Noise Mix | Intra-voice noise blend ratio ($0.0$ to $1.0$) | `nm0.3` |
| `ns` | Noise Source | Noise mode ($0$=GB 15-bit LFSR, $1$=GB 7-bit, $2$=White, $3$=Pink) | `ns1` |
| `nt` | Noise Type | Vintage chip preset ($0$=MOS6581, $1$=NES, $2$=POKEY) | `nt0` |

---

## 3. Waveform Selectors (`w`)

| Syntax | Waveform Name | Synthesis Algorithm |
| :---: | :--- | :--- |
| `w0` | Sine | Polynomial lookup with Taylor approximation |
| `w1` | Pulse / Square | PolyBLEP anti-aliased analytic oscillator (PWM modulated) |
| `w2` | Sawtooth | PolyBLEP analytic descending ramp |
| `w3` | Inverted Saw | PolyBLEP analytic ascending ramp |
| `w4` | Triangle | PolyBLEP analytic integrated square |
| `w5` | Noise | Standalone vintage LFSR chiptune noise |
| `w6` | Wavetable / Sample | Mipmapped sample/wavetable playback (`sw` wave index) |

---

## 4. Voice State Querying (`?` and `??`)

You can inspect the live parameter state of any voice from the REPL:

```forth
# Compact query of voice 0
v0 ?
# Output: v0 f440.00 a0.80 w2 k1200.00 q4.00 m1 p0.00 nm0.00 ns0

# Verbose breakdown including envelope and automation state
v0 ??
```

---

## 5. Automation Commands

Skode features built-in syntax for sample-accurate parameter ramps:

```forth
# Define automation profile 100: linear ramp on 'bend' to +2.0 semitones over 120ms (0.12s)
auto! 100 [ ramp bend 2.0 in 0.12 ]

# Attach profile 100 to voice 0 lane 0 and start execution
v0 ; aa 0 100 ; as 0
```

For complete automation syntax and collision rules, see [docs/07-automation.md](file:///home/stewartj/book/sk3/docs/07-automation.md).

---

## 6. Unified Envelopes, LFOs, Filter Key-Tracking & Global FX (v6.0.0)

`sk3` 6.0.0 introduces a unified numeric-target modulation syntax and dedicated global spatial buses:

- **Targets (`0..8`):** `0=amp`, `1=filter`, `2=pitch`, `3=cz`, `4=pwm`, `5=pan`, `6=res`, `7=noise`, `8=delay_send`.
- **`env <target> a d [s r]`**: ADSR envelope (linear attack, RC ease-out decay/release). Legacy `t`, `kt`/`ft`, `pt`, `ct`, `pwt` remain as aliases.
- **`(t0 l0 ...) menv <target>`**: Multistage envelope (legacy `te`, `fte`, `pte`, `cte` remain as aliases).
- **`lfo <target> rate_hz depth [shape [delay_sec]]`**: Control-rate LFO (`0=tri`, `1=sine`, `2=saw`, `3=square`) that composes additively (`base + env + lfo`) without destination collisions.
- **`jk <0..1>`**: TPT State-Variable Filter cutoff key-tracking centered on C4 (`261.63 Hz`).
- **`csend <0..1>` / `chorus [rate depth level fb]`**: Shared stereo chorus bus.
- **`rsend <0..1>` / `reverb [type level damp room]`**: Shared algorithmic reverb bus (`0=Room`, `1=Hall`, `2=Plate`, `3=Cavern`).
