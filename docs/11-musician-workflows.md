# Musician & Performer Workflows

`sk3` is built to move cleanly between **live-coding**, **stage performance**, and **studio production** without changing sound engines. This guide maps each workflow to the exact features in `sk3` `v7.0`.

---

## 1. Algorave & Live Coding

**Goal:** Build and mutate a groove live without audio dropouts, timing drift, or accidentally nuking the main beat.

### Core Habits on Stage
- **Start from a labeled palette**: Load a starter like [demos/algorave-live.sk](../demos/algorave-live.sk) where drums (`gen!`), FX buses, and voices are pre-wired and silent until you bring them in.
- **Respect `[RT]` vs. `[IMM]`**:
  - `[RT]` words (`t`, `f`, `k`, `q`, `a`, `p`, etc.) are safe inside patterns and real-time sweeps.
  - `[IMM]` words (file loading, `gen!`, heavy setup) belong at boot or between transitions.
  - Check any word's tag live with `help <word>`.
- **Inspect without stopping**:
  - `v5 ?` — inspect voice 5's current patch and state.
  - `y4 ys` — inspect pattern 4.
  - `scene_show` — view defined scenes and chains.
- **Use `rack!` / containers for risky experiments**:
  - Put your main kick/bass in container `0` and audition new leads or textures in container `1`. Because containers isolate voice, wave, pattern, and scene budgets, a wild patch in container `1` cannot overwrite container `0`'s voices or patterns.
- **Quantized transitions**:
  - Use `scene/cue` to queue the next section on a bar/loop boundary rather than hard-cutting mid-bar.
- **Browser Algorave**:
  - Run `skred_audio.wasm` via [wasm/skred_worklet_processor.js](../wasm/skred_worklet_processor.js) (or [sk3 Web Studio](https://octetta.github.io/skred-web/)) for zero-install browser sets.

---

## 2. Live Stage Musician

**Goal:** Predictable, low-latency, crash-proof playback with hardware MIDI controllers and instant setlist switching.

### Stage-Ready Setup
- **Precompile songs into `.skb` cartridges**:
  ```bash
  ./build/sk3 --export-skb song01.sk song01.skb
  ```
  Playing `sk3 song01.skb` (or loading it into a rack via `ctr/load`) skips Skode parsing/compilation at load time and starts deterministically with all waves, patches, patterns, and scenes packed into one file.
- **Hardware MIDI & Polyphony**:
  - Configure polyphonic voice pools (`/pg`, `/pp`) and bind MIDI channels, note ranges, or CCs to voices and patterns (`/mv`, `/mp`, `/mb`).
  - From embedded hosts, inject raw MIDI bytes directly with `skred_midi_inject_raw()`.
- **Headless / Small-Board Deployment**:
  - List audio devices with `sk3 -l`, pin your interface with `-o<id>` / `-i<id>`, and set buffer size with `-r<frames>` (default `128`).
  - Run `-n` for headless stage boxes or remote control over UDP (`-p60440`) / TCP (`--tcp 60440`).
- **Safety & Arrangement**:
  - Use `scene/def`, `scene/cue`, and `song/step` for structured setlists.
  - Keep a panic/mute binding handy when playing live triggers alongside sequenced backing tracks.

---

## 3. Studio Musician & Producer

**Goal:** Deep sound design, modular layering, live sampling, sample-accurate automation, and clean stems.

### Modular Racks & Shareable Cartridges
- **Combine `.sk` and `.skb` in one rack**:
  - Load a `.skb` drum kit or synth cartridge into an isolated container (`ctr/load` / `rack/load`), then layer live `.sk` patches in adjacent containers.
  - `skred_bundle_load_ex()` remaps virtual voices, waves, patterns, and scenes into the container's private slots while leaving your session's global tempo and master volume untouched.
- **Live RAM Sampling & Slicing**:
  - Capture audio into RAM from live input (`w7`/`w8`), a single voice, dry bus, or master (`<r`).
  - Auto-trim at zero crossings (`w<>`, `w!`), install into a wave slot (`/r`), and slice/loop with cue points (`vc`).
- **Sample-Accurate Automation**:
  - Use named-target envelopes and LFOs (`env` / `lfo` targeting `AMP`, `FILT`, `PITCH`, `PWM`, `PAN`, `RES`, `CZ`, `NMIX`, `DELAY`) and lock-free automation lanes (`auto!`, `aa`, `as`) for deterministic sweeps (see [07. Automation Lanes](07-automation.md)).
- **Stems, Scope & Archiving**:
  - Route individual voices to recording tracks (`record_track`) and monitor with the real-time scope tap (`skred_scope_tap_set/read`).
  - Export finished patches or kits as `.skb` cartridges (`--export-skb`) to reuse in future sessions or publish directly to [player-card.html](../wasm/player-card.html).
