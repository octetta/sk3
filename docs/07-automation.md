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

## 2. Destination Targets

| Target Name | Destination Mask | Modulated Parameter | Range / Units |
| :--- | :--- | :--- | :--- |
| `bend` | `DEST_MASK_PITCH` | Pitch offset | Semitones (e.g. `+2.0`, `-12.0`) |
| `amp` / `a` | `DEST_MASK_AMP` | Voice amplitude | Linear gain ($0.0$ to $1.0$) |
| `cutoff` / `k` | `DEST_MASK_CUTOFF` | Filter cutoff | Frequency in Hertz ($20.0$ to $20000.0$) |
| `q` | `DEST_MASK_RESONANCE` | Filter resonance | $Q \ge 0.5$ |
| `pwm` | `DEST_MASK_PWM` | Pulse width duty | Ratio ($0.01$ to $0.99$) |
| `pan` / `p` | `DEST_MASK_PAN` | Stereo balance | Panning ($-1.0$ to $+1.0$) |
| `noise_mix` / `nm` | `DEST_MASK_NOISE_MIX` | Intra-voice noise blend | Ratio ($0.0$ to $1.0$) |

---

## 3. Automation DSL Command Reference

All automation commands operate in the context of the currently scoped voice (`v0`, `v1`, etc.):

### `auto!` — Define an Automation Profile
```forth
<id> auto! <dest> <curve> <duration_ms>
```
- `<id>`: Integer profile identifier (e.g. `100`).
- `<dest>`: Target destination symbol (`bend`, `amp`, `cutoff`, `nm`).
- `<curve>`: Transition curve (`ramp`, `exp`, `log`, `smooth`).
- `<duration_ms>`: Duration of the sweep in milliseconds.

*Example*:
```forth
# Define profile 100 as a linear pitch bend over 150 ms
100 auto! bend ramp 150

# Define profile 101 as a volume slide over 200 ms
101 auto! amp ramp 200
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
