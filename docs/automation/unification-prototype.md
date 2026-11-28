# Section 9 Architectural Unification: Envelopes, Modulators & Automation

## 1. Executive Summary

As explored in Section 9 of the SK3 Automation Specification, this milestone prototyped the unification of hardcoded synthesizer envelopes (`amp_envelope`, `filter_envelope`, etc.) and modulators into the sample-accurate Automation Lane substrate.

Previously, SK3 had separate, hardcoded DSP and data structures for:
1. ADSR / Multistage amplitude envelopes (`envelope_t`).
2. Filter cutoff envelopes (`sv.filter_envelope`).
3. Oscillator pitch/frequency envelopes (`sv.freq_envelope`).
4. Discrete LFO/tremolo modulators (`sv.amp_mod_osc`, etc.).

By introducing:
- **Relative modulation destinations** (`SYNTH_OP_PITCH_BEND`, `SYNTH_OP_AMP_BEND`).
- **Sustain gating instruction** (`AUTO_INSTR_SUSTAIN`).
- **Interactive note lifecycle hooks** (`auto_voice_trigger`, `auto_voice_release`).
- **ADSR DSL and builder adapters** (`adsr` keyword, `auto_def_init_adsr`).

SK3 4.0.0 demonstrates that **arbitrary multi-stage envelopes and dynamic modulators can be authored and executed entirely within automation lanes**, offering greater expressive power while eliminating architectural duplication.

---

## 2. Solving the Pitch Clobbering Problem: Relative Modulation

### 2.1 The Issue with Absolute Destinations
Directly automating `SYNTH_OP_PITCH` overwrites `sv.freq[voice]`. While ideal for step sequencers and arpeggiators, it clobbers keyboard notes played interactively by the musician or sequenced externally.

### 2.2 Relative Modulation Substrate
SK3's DSP oscillator core calculates pitch via:
$$\text{semitones} = \text{freq\_bend} \times \text{range} + \text{offset}$$
$$\text{gain} = 2.0^{(\text{semitones} / 12.0)}$$

We added first-class automation destinations:
- `SYNTH_OP_PITCH_BEND` (Opcode 9, mask `SYNTH_DEST_MASK_PITCH_BEND`): normalized bipolar relative bend ($-1.0 \dots +1.0$, mapping to `freq_bend_set`).
- `SYNTH_OP_AMP_BEND` (Opcode 10, mask `SYNTH_DEST_MASK_AMP_BEND`): normalized relative amplitude offset (mapping to `amp_bend_set`).

In ANDS DSL:
```ands
# Pitch blip and release dive that tracks whatever note is played
auto! 1 [ ramp bend 0.5 0.05, ramp bend 0 0.05, sustain, ramp bend -0.5 0.2 ]
```

---

## 3. The Sustain Gate: `AUTO_INSTR_SUSTAIN`

### 3.1 Mechanics
In traditional synthesizer envelopes, note-on begins Attack and Decay, holding at Sustain level until Note-off releases the note.

In the automation runtime:
1. When encountering `AUTO_INSTR_SUSTAIN`, the lane sets `lane->sustaining = true` and halts further instruction advancement.
2. The destination value remains held at the sustain level across arbitrary audio buffer cycles.
3. When `auto_voice_release(voice)` is called (via MIDI note-off, velocity 0, `l` command, or `synth_op_release`):
   - If holding at sustain, `lane->sustaining` clears, immediately executing the release ramp instruction.
   - If released **early** (during Attack or Decay), the active ramp is cancelled, and execution immediately jumps to the post-sustain Release ramp, smoothly interpolating from the interrupted amplitude level to avoid audio clicks.

### 3.2 Note Retrigger
When a new note is triggered on an active voice (`auto_voice_trigger(voice)`):
- All attached automation lanes reset `lane->pc = 0`, resetting envelopes for the new note cleanly.

---

## 4. DSL Syntax and Compatibility Adapters

### 4.1 ADSR DSL Syntax
The compiler frontend (`auto_compile_dsl`) accepts the `adsr` keyword:
```ands
# Compact 4-argument format (attack decay sustain release)
auto! 1 [ adsr amp 0.02 0.1 -6.0 0.35 exp ]

# Fully explicit 7-argument format (start peak att sus dec end rel [curve])
auto! 2 [ adsr filter 200 6000 0.05 1200 0.15 200 0.4 quad ]
```

### 4.2 Raw Multi-Stage MSEG
Musicians can also author arbitrary multi-stage envelopes with unlimited segments:
```ands
auto! 3 [ set filter 150, ramp filter 800 0.02, ramp filter 4000 0.08 exp, ramp filter 1000 0.2 linear, sustain, ramp filter 150 0.4 exp ]
```

---

## 5. Backward Compatibility & Performance Guarantees

1. **Zero Degradation**: Legacy `sv.amp_envelope`, `sv.filter_envelope`, and existing DSP paths remain 100% intact and functional.
2. **Deterministic Real-Time Safety**: Zero dynamic allocation (`malloc`/`free`), zero lock contention, zero string parsing on the audio callback.
3. **100% CTest Pass Rate**: All 23 test suites pass cleanly.
