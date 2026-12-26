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
| `on` / `off` | Gate Trigger | Note on with optional velocity (`0..1`, default `1`) / note off (legacy `l1`/`l0`) | `on` (or `on 0.8`) |
| `w` | Waveform | Waveform selector index ($0$–$8$) | `w2` (Sawtooth) |
| `k` | Filter Cutoff | Cutoff frequency in Hertz | `k1200` |
| `q` | Resonance | Resonance ($Q \ge 0.5$) | `q2.0` |
| `m` | Filter Mode | Mode index ($0$=Off, $1$=LP, $2$=HP, $3$=BP, $4$=Notch, $6$=LP+BP) | `m1` (Lowpass) |
| `jd` | Filter Drive | Hyperbolic tangent saturation drive | `jd2.5` |
| `p` | Pan | Stereo pan ($-1.0$ = Left, $0.0$ = Center, $+1.0$ = Right) | `p-0.5` |
| `nm` | Noise Mix | Intra-voice noise blend ratio ($0.0$ to $1.0$) | `nm0.3` |
| `ns` | Noise Source | Noise mode ($0$=unpitched white noise, $1$=pitch-tracking LFSR) | `ns1` |
| `nt` | Noise Type | Hardware LFSR preset ($0$=SID, $1$..$4$=POKEY, $5$..$6$=NES, $7$=custom) | `nt0` |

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

## 6. Unified Envelopes, LFOs, Filter Key-Tracking & Global FX (v6.0+)

`sk3` 6.0+ introduces a unified numeric-target modulation syntax, harmonic frequency ratios (`fr`), and dedicated global spatial buses:

- **Targets (`0..8`):** `0=amp`, `1=filter`, `2=pitch`, `3=cz`, `4=pwm`, `5=pan`, `6=res`, `7=noise`, `8=delay_send`.
- **`env <target> a d [s r]`**: ADSR envelope (linear attack, RC ease-out decay/release). Legacy `t`, `kt`/`ft`, `pt`, `ct`, `pwt` remain as aliases.
- **`(t0 l0 ...) menv <target>`**: Multistage envelope (legacy `te`, `fte`, `pte`, `cte` remain as aliases).
- **`lfo <target> rate_hz depth [shape [delay_sec]]`**: Control-rate LFO (shapes aligned with `w`: `0=SIN`, `1=SQR`, `2=SAW`, `3=SAW_UP`, `4=TRI`; targets: `AMP`, `FILT`, `PITCH`, `CZ`, `PWM`, `PAN`, `RES`, `NMIX`, `DELAY`) that composes additively (`base + env + lfo`) without destination collisions.
- **`fr <ratio> [offset_hz]`**: Frequency multiplier & linear Hz offset (`effective_hz = base_hz * ratio + offset_hz`), propagated across `G`-linked voices.
- **`jk <0..1>`**: TPT State-Variable Filter cutoff key-tracking centered on C4 (`261.63 Hz`).
- **`csend <0..1>` / `chorus [rate depth level fb]`**: Shared stereo chorus bus.
- **`rsend <0..1>` / `reverb [type level damp room]`**: Shared algorithmic reverb bus (`0=Room`, `1=Hall`, `2=Plate`, `3=Cavern`).

### `env` & `lfo` Target Dependencies and Units

| Target | Name | Required Companion / Mode | Extra Depth for `env` | `lfo` Depth Units & Typical Range |
| :---: | :--- | :--- | :--- | :--- |
| `0` | Amp | None | None | `0..1` multiplier (`0.2..0.7` tremolo) |
| `1` | Filter | `j1`..`j6` (`j` != 0) | `kd <hz>` (default `0`) | **Hz** added to `k` (`200..2500` Hz) |
| `2` | Pitch | None | `pd <semitones>` (default `0`) | **Semitones** (`0.1..0.4` vibrato, `7..12` siren) |
| `3` | CZ | `c <mode> <dist>` | `cd <depth>` (default `0`) | `-1..1` added to distortion (`0.15..0.5`) |
| `4` | PWM | `w1` (PolyBLEP Pulse) | `pwd <depth>` (default `0`) | `-1..1` added to pulse width (`0.15..0.35`) |
| `5` | Pan | Stereo output | None | `0..1` centered at `0` (`0.3..0.8`) |
| `6` | Res | `j1`..`j6` (`j` != 0) | None | Centered at current `q` (`0.5..3.0`) |
| `7` | Noise | `ns`/`nt` | None | Centered at current `nm` (`0.1..0.4`) |
| `8` | Delay Send | `r1..r4` + `DL`/`DD` | None | Centered at current `ds` (`0.1..0.5`) |

For practical synthesis patches and drum recipes using these targets, see [docs/08-sound-design-recipes.md](file:///home/stewartj/book/sk3/docs/08-sound-design-recipes.md).

### 4-Head Eltro / Granular Mode (`[RT]`)

Any wavetable voice (or live audio input `w7`/`w8`) can run in 4-head Hann-windowed granular / Eltro rate-changer mode using `[RT]` words:

| Word | Aliases | Arguments | Description |
| :--- | :--- | :--- | :--- |
| `grain` | `gr`, `grain/on` | `[0\|1]` | Enable, disable, or toggle 4-head granular mode |
| `grain/size` | `gms`, `gs` | `<ms>` | Hann window size in milliseconds (`1..500`, default `25`) |
| `grain/semi` | `gsemi` | `<semitones>` | Pitch shift in semitones (`-36..+36`) |
| `grain/pitch` | `gp` | `<ratio>` | Direct pitch ratio (`-8..8`, negative = reverse grains) |
| `grain/tempo` | `gt` | `<ratio>` | Buffer scan speed (`1.0` = normal, `0.0` = freeze) |
| `grain/jitter` | `gjms`, `gj` | `<ms>` | Random latch offset in milliseconds (`0` = strict Eltro) |
| `grain/freeze` | `gfreeze`, `gfz` | `[0\|1]` | Toggle or set freeze (`grain/tempo 0.0` vs `1.0`) |

See [demos/v7_granular_eltro.sk](file:///home/stewartj/book/sk3/demos/v7_granular_eltro.sk) for an interactive wavetable & live-input example.
