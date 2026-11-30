# Skode Language Guide

**Skode** is a terse, Forth-inspired concatenative domain-specific language designed for realtime sound design, livecoding, and machine-generated sequencing.

---

## 1. Mental Model: Stack & Voice Scoping

Skode executes tokens sequentially from left to right:
1. **Numbers** push onto an internal operand stack.
2. **Commands** consume arguments from the stack and apply them to the currently scoped voice(s).
3. **Voice Scoping Prefix**: `v<index>` sets the active target voice until another voice prefix is encountered:
   - `v0`: Target voice 0.
   - `v*`: Target all voices simultaneously (broadcast).
   - `v1..3`: Target voices 1, 2, and 3.

```forth
# Set voice 0 to MIDI note 60 (Middle C) with 0.8 amplitude
v0 60 n 0.8 a

# Shorthand parameter syntax:
v0 n60 a0.8
```

> [!NOTE]
> When piping multiple compound operations or attaching automation lanes, use `;` to explicitly clear the operand stack between expressions.

---

## 2. Core Voice Parameters

| Command | Parameter | Arguments / Units | Example |
| :--- | :--- | :--- | :--- |
| `f` | Frequency | Frequency in Hertz ($>0.0$) | `440.0 f` or `f440` |
| `n` | Note | MIDI note number ($0$–$127$) | `60 n` or `n60` |
| `a` | Amplitude | Gain ($0.0$ = silent, $1.0$ = unity) | `0.5 a` or `a0.5` |
| `w` | Waveform | Waveform selector index ($0$–$8$) | `2 w` (Sawtooth) |
| `k` | Filter Cutoff | Cutoff frequency in Hertz | `1200 k` or `k1200` |
| `q` | Resonance | Resonance ($Q \ge 0.5$) | `4.0 q` or `q4.0` |
| `m` | Filter Mode | Mode index ($0$=Off, $1$=LP, $2$=HP, $3$=BP, $4$=Notch, $6$=LP+BP) | `1 m` (Lowpass) |
| `jd` | Filter Drive | Hyperbolic tangent saturation drive | `2.5 jd` |
| `p` | Pan | Stereo pan ($-1.0$ = Left, $0.0$ = Center, $+1.0$ = Right) | `-0.5 p` |
| `nm` | Noise Mix | Intra-voice noise blend ratio ($0.0$ to $1.0$) | `0.3 nm` |
| `ns` | Noise Source | Noise mode ($0$=GB 15-bit LFSR, $1$=GB 7-bit, $2$=White, $3$=Pink) | `1 ns` |
| `nt` | Noise Type | Vintage chip preset ($0$=MOS6581, $1$=NES, $2$=POKEY) | `0 nt` |

---

## 3. Waveform Selectors (`w`)

| Index | Waveform Name | Synthesis Algorithm |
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
# Define automation profile 100: linear ramp on 'bend' over 120ms
100 auto! bend ramp 120

# Attach profile 100 to voice 0 lane 0 and start with target +2.0 semitones
; 0 100 aa; 0 2.0 as
```

For complete automation syntax and collision rules, see [docs/07-automation.md](file:///home/stewartj/book/sk3/docs/07-automation.md).
