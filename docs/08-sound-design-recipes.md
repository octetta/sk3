# Sound Design & Synth Recipe Book

A practical cookbook for designing drums, classic analog, FM, Casio CZ, and modern electronic sounds in **sk3** (v6.0+). Every recipe can be pasted directly into the `./build/sk3` REPL or saved in a `.sk` script.

> **Hear them all in action:** Run `./build/sk3 demos/v6_recipes_showcase.sk` ([demos/v6_recipes_showcase.sk](file:///home/stewartj/book/sk3/demos/v6_recipes_showcase.sk)) for an automated 8-scene tour featuring solo spotlights and full layered mixes.

---

## 1. Signal Flow & Quick Mental Model

Every voice in `sk3` follows a clean subtractive + phase/FM pipeline:

1. **Oscillator (`w`)**: `w0` Sine, `w1` PolyBLEP Pulse (PWM via `pw`), `w2` Sawtooth, `w3` Inverted Saw, `w4` Triangle, `w5` Vintage LFSR Noise, `w6` Wavetable/Sample (`sw`), `w15+` Built-in DWG/ESQ-1 wavetables.
2. **Phase & FM Shaping**:
   - **FM / PM (`F`, `FF2`, `fr`)**: Route another voice as a phase modulator (`F<src> FF2 <depth>`) and use `fr <ratio> [offset_hz]` for harmonic/inharmonic ratios.
   - **Casio CZ Phase Distortion (`c <mode> <dist>`)**: Waveshapes a sine/phase accumulator without needing a filter.
   - **Intra-voice Noise (`ns`, `nt`, `nm`)**: Mix white (`ns0`) or pitch-tracking LFSR chiptune noise (`ns1`, `nt0..6`) directly into the voice (`nm <0..1>`) before the filter.
3. **Multimode Filter (`j`)**: `j1` LP, `j1,1` 24dB Ladder LP, `j2` HP, `j3` BP, `j4` Notch, `j6` LP+BP, with cutoff `k`, resonance `q`, key-tracking `jk`, and saturation drive `jd`.
4. **Spatial FX**: `p` stereo pan, `r1..r4 ds` delay bus sends, `csend` global chorus, and `rsend` global reverb.

---

## 2. `env` & `lfo` Target Cheat Sheet (`0..8`)

Unified syntax:
- **`env <target> A D S R [curve]`** — times in seconds (linear attack, RC ease-out decay/release).
- **`(t0 l0 t1 l1 ...) menv <target>`** — multi-stage envelope from an ANDS list.
- **`lfo <target> rate_hz depth [shape [delay_sec]]`** — shapes (aligned with `w`): `0`/`SIN` (default), `1`/`SQR`, `2`/`SAW`, `3`/`SAW_UP`, `4`/`TRI`; targets: `AMP`, `FILT`, `PITCH`, `CZ`, `PWM`, `PAN`, `RES`, `NMIX`, `DELAY`; rate: `0.01..100` Hz.

| Target | Name | Needs to Work | Extra Depth for `env` | `lfo` Depth Units & Sweet Spots |
| :---: | :--- | :--- | :--- | :--- |
| **`0`** | **Amp** | Nothing extra | None | `0..1` multiplier (`0.2..0.7` tremolo) |
| **`1`** | **Filter** | Active filter (`j1`..`j6`) | **`kd <hz>`** (default `0`) | **Hz** added to `k` (`200..2500` Hz) |
| **`2`** | **Pitch** | Nothing extra | **`pd <semitones>`** (default `0`) | **Semitones** (`0.1..0.4` vibrato, `7..12` siren) |
| **`3`** | **CZ** | Active CZ (`c <mode> <dist>`) | **`cd <depth>`** (default `0`) | **`-1..1`** added to `dist` (`0.15..0.5`) |
| **`4`** | **PWM** | Pulse wave **`w1`** | **`pwd <depth>`** (default `0`) | **`-1..1`** added to `pw` (`0.15..0.35`) |
| **`5`** | **Pan** | Stereo output | None (drives pan directly) | **`0..1`** centered at `0` (`0.3..0.8`) |
| **`6`** | **Res** | Active filter (`j1`..`j6`) | None (drives `q`) | Centered at current `q` (`0.5..3.0`) |
| **`7`** | **Noise** | Noise source (`ns`/`nt`) | None (drives `nm`) | Centered at current `nm` (`0.1..0.4`) |
| **`8`** | **Delay Send** | Bus routed (`r1..r4`) + `DL`/`DD` | None (drives `ds`) | Centered at current `ds` (`0.1..0.5`) |

> [!TIP]
> **Common Gotcha:** If `env 1`, `env 2`, `env 3`, or `env 4` seems silent, make sure you set **`kd`**, **`pd`**, **`cd`**, or **`pwd`** (their defaults are `0`), and that `j`, `c`, or `w1` is active!

### Quick BPM-to-Hz LFO Sync Reference
Formula: `Hz = (BPM / 60) / beats_per_cycle`

| Tempo | 1/4 Note | 1/8 Note | 1/8 Dotted | 1/16 Note | 1/8 Triplet |
| :---: | :---: | :---: | :---: | :---: | :---: |
| **120 BPM** | `2.00 Hz` | `4.00 Hz` | `2.67 Hz` | `8.00 Hz` | `6.00 Hz` |
| **128 BPM** | `2.13 Hz` | `4.27 Hz` | `2.84 Hz` | `8.53 Hz` | `6.40 Hz` |
| **140 BPM** | `2.33 Hz` | `4.67 Hz` | `3.11 Hz` | `9.33 Hz` | `7.00 Hz` |

---

## 3. Drums Three Ways

### Way 1: Real-Time Synth Voices (`env`, `pd`, `ns`/`nt`, `fr`)
Great when you want live-tweakable drum voices without baking wavetables:

```skode
# 808/909-style Kick: Sine + fast 30-semitone pitch drop + warm filter drive
v0 w0 n31 a2.5 j1 k1800 q1.1 jd2.2
v0 env 0 0.001 0.30 0.0 0.04
v0 env 2 0.001 0.045 0.0 0.02 pd 30
v0 on

# Synth Snare: Driven triangle body + sustained white-noise crack via env 7
v1 w4 n56 a2.5 ns0 nm0.78 j1 k9000 q1.1 jd2.0
v1 env 0 0.001 0.20 0.0 0.05
v1 env 2 0.001 0.045 0.0 0.02 pd 12
v1 env 7 0.001 0.18 0.35 0.05
v1 on

# Crisp Closed Hi-Hat: Unpitched white noise (w6) + highpass (j2)
v2 w6 a2.0 j2 k5200 q1.8
v2 env 0 0.001 0.065 0.0 0.025
v2 on

# FM Metallic Cowbell / Perc: 1.481 square/FM ratio -> bright 2.6 kHz bandpass
v4 w1 m1 a1 fr 1.481 env 0 0.001 0.14 0.0 0.04
v3 w1 a0.5 FF2 F4,2.8,0 j3 k2600 q2.2 env 0 0.001 0.18 0.0 0.05
v3 G4 H4 f540 on
```

### Way 2: Procedural Physical Modeling (`gen!`)
Synthesizes analog drum circuits directly into wavetable slots `100..127` as one-shot samples:

```skode
# Punchy 909 kick -> slot 100
[drum:kick p:155 end:45 d:0.36 c:0.35 drive:0.2] 100 gen!
v0 w100 a-4 on

# Resonant electro snare -> slot 101
[drum:snare snap:0.75 d:0.07 tail:0.18 f:2900] 101 gen!
v1 w101 a-6 on

# Closed & open hi-hats -> slots 102, 103
[drum:hat open:0 d:0.045] 102 gen!
[drum:hat open:1 d:0.42] 103 gen!

# Stereo multi-burst handclap -> slot 104
[drum:clap bursts:3 spread:11 tail:0.22 f:1100] 104 gen!
```

### Way 3: KSynth Array-DSP (`ks` / `k>w` / `/k`)
Build custom waveshaped drums or FM clangs using `ksynth` array math and load them into a wavetable slot (`k>w slot sample_rate one_shot`), or load built-in slots with `/k`:

```skode
# Custom tanh-driven sub kick (22050 samples @ 44100 Hz, one-shot=1)
[t:(!22050)%44100; p:45+130*exp(-45*t); env:exp(-8*t); tanh(2.2*sin(6.283*+\(p%44100)))*env] ks
k>w 105 44100 1
v5 w105 a-4 on
```

---

## 4. Classic Analog (Vince Clarke / Juno / Moog)

### Juno-Style Chorus PWM Pad
```skode
chorus 0.45 0.55 0.50 0.15
reverb 1 0.35 0.45 0.70

v0 w1 pw0.5 a-8 j1,1 k900 q1.2 jk0.4
v0 env 0 0.25 0.40 0.80 0.90
v0 env 1 0.35 0.60 0.40 0.80 kd 1400
v0 lfo PWM 0.60 0.28 SIN           # 0.6 Hz sine PWM sweep
v0 csend 0.45 rsend 0.30
v0 n60 on
```

### Vince Clarke / Moog Detuned Ladder Bass
```skode
v0 w2 a-8 j1,1 k220 q2.5 jd1.8 jk0.3
v0 env 0 0.004 0.25 0.20 0.08
v0 env 1 0.002 0.18 0.00 0.08 kd 2600
v0 >1                              # clone v0 into v1
v1 N0,7 p-0.15                     # +7 cents detune, panned slightly left
v0 p0.15 G1 H1                     # v0 triggers & passes velocity to v1
v0 n36 on
```

### Portamento Analog Lead
```skode
v2 w2 a-8 g0.065 j1,1 k1400 q1.6 jd1.2 jk0.5
v2 env 0 0.02 0.30 0.70 0.25
v2 env 1 0.01 0.25 0.35 0.20 kd 1800
v2 lfo PITCH 5.2 0.22 SIN 0.20     # delayed vibrato (0.20s)
v2 csend 0.20 rsend 0.25
v2 n64 on
```

---

## 5. FM & Casio CZ

### 2-Op / 3-Op Yamaha-Style FM Bell / E-Piano
Because `G`-linked voices follow pitch and `fr` multiplies frequency, a decaying modulator creates authentic evolving FM brightness:

```skode
# v2 = shimmer modulator (3.5x inharmonic chime, short transient)
v2 w0 m1 a1 fr 3.5 env 0 0.001 0.25 0.00 0.10

# v1 = main modulator (2x harmonic ratio, modulates carrier v0; modulated by v2)
v1 w0 m1 a1 fr 2.0 FF2 F2,1.4,0 env 0 0.002 0.90 0.00 0.40

# v0 = carrier modulated by v1 (3-op serial FM stack!)
v0 w0 a-4 FF2 F1,2.4,0 j1 k5500 env 0 0.002 1.60 0.15 0.80
v0 G1,2 H1,2 rsend 0.35 n60 on
```

### Casio CZ Phase-Distortion Bass / Lead
```skode
v0 w0 c 1 0.20 a-8
v0 env 0 0.005 0.20 0.70 0.25
v0 env 3 0.010 0.35 0.25 0.20 cd 0.65
v0 lfo CZ 4.5 0.12 SIN             # subtle CZ shimmer
v0 rsend 0.25
v0 n64 on
```

---

## 6. Contemporary Electronic

### Diplo / Major Lazer Moombahton Supersaw Lead
```skode
v0 w2 a-1.5 p0.18 g0.035 j1,1 k1400 q2.0 jd1.8
v0 env 0 0.003 0.16 0.65 0.08
v0 env 1 0.002 0.14 0.30 0.06 kd 2600
v0 lfo PITCH 5.6 0.18 SIN 0.10
v0 csend 0.45 rsend 0.28
v0 >1
v1 w1 pw0.40 N0,10 p-0.18               # +10 cents wide stereo saw+pulse stack
v0 G1 H1 n67 on
```

### Skrillex-Style Wobble & FM Vowel Growl
```skode
# Option A: Classic dubstep LFO filter wobble (7.0 Hz = 1/8T @ 140 BPM)
v0 w2 a0.5 j1,1 k1400 q4.8 jd3.2
v0 env 0 0.005 0.10 0.95 0.05
v0 lfo FILT 7.0 1200 SIN
v0 n36 on

# Option B: Aggressive FM vowel growl (2x+1.5Hz FM + driven bandpass formant sweep)
v1 w0 m1 a1 fr 2.0,1.5 env 0 0.005 0.35 0.70 0.06
v0 w0 a1.0 FF2 F1,6.5,0 j3 k900 q3.8 jd3.0
v0 env 1 0.01 0.24 0.15 0.05 kd 1500
v0 lfo FILT 7.0 700 TRI
v0 G1 H1 n36 on
```

### Aphex Twin / IDM Stepped Glitch & Vintage Noise
```skode
v0 w1 pw0.25 ns1 nt0 nm0.25 a-8 j3 k1400 q4.5
v0 env 0 0.002 0.12 0.00 0.04
v0 lfo FILT 11.0 1200 SQR             # shape 1 (SQR) = stepped S&H-style filter jumps
v0 lfo PWM 7.5 0.30 SQR               # stepped PWM jumps
v0 n55 on
```

---

## 4-Head Eltro & Granular Recipes (`v7.1`)

All granular words (`grain`, `gms`, `gsemi`, `gp`, `gt`, `gjms`, `gfz`) are `[RT]` and apply to sample buffers (`tts!`, `gen!`, `.wav`, `w82..w99`) and live audio input (`w7` / `w8`); PolyBLEP and single-cycle wavetables pass through unaffected. All four continuous parameters (`grain/size`, `grain/pitch`, `grain/tempo`, `grain/jitter`) can also be automated with `auto!` / `auto/run`.

> **Tip (volume consistency):** When shifting `gsemi` or `gt` on pitched material with `gjms 0`, the 4 overlapping heads can constructively/destructively interfere (causing comb-filtered volume swings). Adding `gjms 10..25` decorrelates the heads and evens out loudness.

### Pitch Shift Without Changing Duration (Eltro / Live Input)
```skode
# Wavetable or TTS phrase shifted +5 semitones at original speed (gt 1.0, gjms 0)
v0 w100 a-1.0 e .005 2.0 0 .15 grain 1 gms 28 gsemi 5 gt 1.0 gjms 0 on

# Live microphone / line-in pitch shifter (-5 semitones, ~22 ms window)
v1 w7 a-1.0 e grain 1 gms 22 gsemi -5 gt 1.0 gjms 0 on
```

### Stereo Detuned Live / Wavetable Thickener (Doubler)
```skode
# Dry live input (w7) panned left + micro-detuned (+0.15 semi) granular voice panned right
v1 w7 a-3.0 p-.30 e on
v0 w7 a-3.0 p.30  e grain 1 gms 22 gsemi 0.15 gt 1.0 gjms 0 on

# Wavetable version (replace w7 with any wavetable slot, e.g. w100)
# v1 w100 a-3.0 p-.30 e .005 2.0 0 .15 on
# v0 w100 a-3.0 p.30  e .005 2.0 0 .15 grain 1 gms 28 gsemi 0.15 gt 1.0 gjms 0 on
```

### Time-Stretch / Speed-Up Without Changing Pitch
```skode
# Half-speed slow stretch (gt 0.50) or chipmunk-free speed-up (gt 1.65)
v0 w100 a-1.0 e .005 3.2 0 .15 grain 1 gms 28 gsemi 0 gt 0.50 gjms 0 on
```

### Frozen Granular Cloud & Reverse Shimmer
```skode
# Freeze scan head (gfz 1), add 85 ms jitter + octave-up shimmer + delay/reverb
v2 w104 a-4.0 p.28 e .02 2.4 0 .40 ds .42 rsend .38
v2 grain 1 gms 68 gsemi 12 gfz 1 gjms 85 on

# Reverse grains moving forward through the buffer (gp -1.0)
v3 w104 a-2.5 e .005 1.8 0 .25 grain 1 gms 32 gp -1.0 gt 0.50 gjms 0 on
```

See [demos/v7_tts_eltro.sk](file:///home/stewartj/book/sk3/demos/v7_tts_eltro.sk) and [demos/v7_granular_eltro.sk](file:///home/stewartj/book/sk3/demos/v7_granular_eltro.sk) for full runnable examples.
