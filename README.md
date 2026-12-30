# sk3 — Audio Engine & Skode Runtime

<p align="center">
  <img src="docs/assets/osko.png" alt="Osko the mascot" width="64" height="64" />
  <br>
  <em>Meet <strong>Osko</strong>, the official mascot of <code>sk3</code></em>
</p>

[![CI](https://github.com/octetta/sk3/actions/workflows/ci.yml/badge.svg?branch=main)](https://github.com/octetta/sk3/actions/workflows/ci.yml)
[![CodeQL](https://github.com/octetta/sk3/actions/workflows/codeql.yml/badge.svg?branch=main)](https://github.com/octetta/sk3/actions/workflows/codeql.yml)
[![Release](https://img.shields.io/github/v/release/octetta/sk3?color=blue)](https://github.com/octetta/sk3/releases)
[![C99](https://img.shields.io/badge/C-99-00599C?logo=c&logoColor=white)](CMakeLists.txt)
[![License: MIT](https://img.shields.io/badge/License-MIT-yellow.svg)](LICENSE)
[![Credits](https://img.shields.io/badge/credits-acknowledgements-purple.svg)](CREDITS.md)

`sk3` is a lightweight, deterministic C99 polyphonic synthesizer, live sampler, and modular sequencer controlled by an embedded Forth-inspired livecoding language called **Skode**.

- **For Musicians & Livecoders:** Playable browser studio (`AudioWorklet` WASM), isolated modular racks, live RAM sampling, WebMIDI, and precompiled `.skb` cartridges.
- **For Developers:** Zero-allocation real-time C99 kernels (`libsk3_dsp.a`, `libsk3_clock.a`, `skred_api.wasm`, TCP/UDP BOP) embeddable in C, JS, or BEAM apps.

👉 **Try in your browser (no install):** **[sk3 Web Studio](https://octetta.github.io/skred-web/)** · **[1-Click Demo (`Midnight Signal`)](https://octetta.github.io/skred-web/player-card.html?skb=demos/midnight_signal.skb)** · **[Interactive Tutorial](https://octetta.github.io/skred-web/learn.html)** · **[Cartridge Player (`.skb`)](https://octetta.github.io/skred-web/player-card.html)**

```bash
# 10 seconds to first sound (native)
make native && ./build/sk3 demos/midnight_signal.sk
```

<p align="center">
  <img src="docs/assets/gui-screenshot.png" alt="sk3 Desktop Engine &amp; Control Server" width="460" />
</p>

---

## Core Engineering Invariants

`sk3` is built for predictable, real-time performance from laptops and browsers (AudioWorklet WASM) down to embedded Linux boards:

- **Zero Dynamic Allocation on the Audio Thread**: No `malloc`, `free`, or blocking locks inside the real-time audio callback.
- **Deterministic Sample-Accurate Timing**: Discrete sample precision for notes, pattern steps, parameter changes, and continuous automation ramps.
- **Clear Execution Split (`[RT]` vs. `[IMM]`)**: Every Skode word is tagged in `help` as **`[RT]`** (real-time opcode, audio-thread safe inside patterns and scheduled events), **`[IMM]`** (immediate control-plane command for setup, file I/O, and inspection), or **`[RT/IMM]`** (hybrid).
- **Sparse Voice Rendering**: Inactive voices bypass DSP processing loops entirely.
- **Schema-Driven Architecture**: Voice layouts, opcode jump tables, and help metadata are declaratively compiled from `.def` schemas.

---

## Feature Overview (`v7.4`)

| Area | Status | Notes |
| :--- | :---: | :--- |
| **Oscillators & Wavetables** | **Solid** | PolyBLEP saw/pulse/triangle, built-in DW8000/ESQ-1/drum banks, MP3/FLAC/WAV loading (`miniaudio`), loop & cue slicing (`vc`). |
| **Filters & Shaping** | **Solid** | Multi-mode resonant SVF (`filt LP/HP/BP/NOTCH` / `j`, `cut`/`k`, `res`/`q`) with wavefold drive (`drive`/`jd`) and bit-crush (`crush`/`bc`). |
| **Modulation & Automation** | **Solid** | Named-target `lfo` / `env` (`AMP`, `FILT`, `PITCH`, `PWM`, `PAN`, `RES`, `CZ`, `NMIX`, `DELAY`), audio-rate FM/AM/RM/PD, and lock-free automation lanes (`auto!`, `aa`, `as`). |
| **Live RAM Sampling & Audio In** | **Solid** | Lock-free RAM capture (`<r` from input, voice, dry, or master), zero-crossing auto-trim (`w<>`, `w!`), wave install (`/r`), and stereo live input (`w7`/`w8`). |
| **Modular Racks, Scenes & Song** | **Solid** | Isolated containers (`rack!`, `rack/load`) with private voice/pattern budgets, quantized scene switching (`scene/def`, `scene/cue`), and song conductor (`song/step`). |
| **MIDI, Polyphony & Control Plane** | **Solid** | Voice pools (`/pg`, `/pp`), MIDI routing/bindings (`/mv`, `/mp`, `/mb`), raw MIDI injection (`skred_midi_inject_raw`), and lock-free control events (`ce` / `EVT_*`). |
| **Scope Tap & Networking** | **Solid** | Lightweight real-time scope tap (`skred_scope_tap_set/read` for Master, Voice, Delay, Track, Audio In), 10-ch SHM scope, polymorphic TCP (port 60440), and 40-byte BOP structs. |
| **Interactive CLI (`uedit`)** | **Solid** | Ghost-text command/file completion, persistent history, live status line, and control-plane event integration. |
| **Modular Kernel & Precompiled `.skb`** | **Solid** | Composable Layer 1 (`libsk3_dsp.a`), Layer 2 (`libsk3_clock.a`), and `SKB1`/`SKBZ` compressed binary bundles (`--export-skb`, `--inspect-skb`, `--decompile-skb`, `sk3 <file.skb>`, `skred_player.wasm`). |
| **Physical Modeling Toolkit** | **Experimental** | Standalone C DSP library (`sk_dsp.h`); available in tests and offline sample rendering DSL (`gen!`, `ksynth`). |

---

## Quick Start

### Build Prerequisites
- C99 compiler (`gcc` or `clang`)
- `make` and `cmake` (>= 3.20)
- ALSA (Linux) or CoreAudio (macOS); Windows cross-build supported via Zig/MinGW

### Compile and Run

```bash
# 1. Compile schema-driven opcode tables and verify boundary invariance
make gen
make test-schema

# 2. Build native binaries and libraries
make native

# 3. Launch interactive REPL (or compile/inspect/decompile/play .skb bundles)
./build/sk3
./build/sk3 --export-skb demos/midnight_signal.sk midnight_signal.skb
./build/sk3 --inspect-skb midnight_signal.skb
./build/sk3 --decompile-skb midnight_signal.skb --wave-dir waves > restored.sk
./build/sk3 midnight_signal.skb
```

### First Sounds in the REPL

Skode supports **readable words + named constants** as well as **terse livecoding shorthand** — mix and match freely:

```forth
# Readable style (great for learning & scripts)
voice 0 wave SAW note 60 amp -6 filt LP cut 1200 res 2.0 vel 1
lfo FILT 2 450 TRI
voice 0 vel 0

# Equivalent terse shorthand (great for fast livecoding)
v0 w2 n60 a-6 j1 k1200 q2.0 l1
v0 l0
```

Explore inside the REPL anytime:
```forth
help 0          # Starter 20 commands
help filter     # Category listing with [RT] / [IMM] indicators
help lfo        # Detailed clauses & usage
const?          # Built-in named constants (SAW, LP, FILT, EVT_*, ...)
voice?          # Inspect current voice
voices?         # Inspect all active voices
```

---

## Documentation Hierarchy

- **[01. Quick Start](docs/01-quick-start.md)**: Tooling, native build steps, and basic interactive commands.
- **[02. Architecture](docs/02-architecture.md)**: Runtime model, audio thread constraints, voice memory layouts, and thread safety.
- **[03. Embedding](docs/03-embedding.md)**: C ABI (`api.h`), CMake integration, library linking, and WebAssembly targets.
- **[04. Skode Language](docs/04-skode-language.md)**: Forth mental model, stack semantics, voice selectors, and command reference.
- **[05. Opcodes & Schemas](docs/05-opcodes-and-schemas.md)**: Declarative `.def` schema pipeline (`mksynth`, `mkopcodes`) and code generation.
- **[06. Control & Networking](docs/06-control-and-networking.md)**: Port 60440 auto-sensing server and Binary Opcode Protocol (BOP).
- **[07. Automation Lanes](docs/07-automation.md)**: Sample-accurate continuous parameter sweeps and collision rules.
- **[08. Sound Design & Synth Recipes](docs/08-sound-design-recipes.md)**: Practical cookbook for `env`/`lfo` targets, drums (`gen!`, `ksynth`, synth voices), classic analog, FM/CZ, and modern electronic patches.
- **[09. SKB Binary Cartridges](docs/09-skb-bundles.md)**: Precompiled `SKB1`/`SKBZ` cartridge format, CLI export/playback, isolated rack/container loading (`ctr/load`), and `skred_player.wasm`.
- **[10. Language & Host Guides](docs/10-language-guides.md)**: Pragmatic integration recipes for C (`libsk3_dsp.a`, `libsk3_clock.a`, `api.h`), Browser JS (AudioWorklet WASM, HTTP/WS), BEAM (Erlang/Elixir/Gleam/LFE via `Port` and TCP/UDP BOP), and Python.
- **[11. Musician & Performer Workflows](docs/11-musician-workflows.md)**: Practical workflows for Algorave live coders, live stage musicians, and studio producers.

### Secondary References & Demos
- **[Generated Opcode Reference](reference/REFERENCE.md)**: Complete 380+ word dictionary reference with Real-Time / Immediate / Hybrid execution tags generated by `mkopcodes`.
- **[Binary Opcode Protocol (BOP) Spec](reference/bop.md)**: Strict 40-byte binary wire layout.
- **[DSP Toolkit Reference](reference/dsp-toolkit.md)**: `sk_dsp.h` waveguide and filter math.
- **[Live Jam Guide](demos/live-jam-guide.md)**: Terminal workflow and arrangement guide.
- **[Tracker Playback Demo](demos/mod-to-skode.md)**: Mod-to-skode player and showcase.
- **[Future-Facing: SRR & MIDI](docs/future-srr-and-midi.md)**: Speculative notes on pairing `sk3` (BOP/Skode) with `srr` / `srr_wire` and MIDI (`minimidio`).
- **[Project History](docs/design-notes/history.md)** & **[Inspirations](docs/design-notes/inspirations.md)**: Historical evolution and architectural lineage.

---

## License & Credits

`sk3` is released under the [MIT License](LICENSE) &copy; 2026 Joseph Ellis Stewart / Octetta.

For third-party library acknowledgements and upstream credits, see [CREDITS.md](CREDITS.md).
