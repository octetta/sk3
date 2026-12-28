# sk3 Demos & Racks

Run any demo with `./build/sk3 <file.sk>`, or compile to a standalone cartridge with `./build/sk3 --export-skb <file.sk> out.skb`.

## Modular Racks (`demos/racks/`)
Self-contained instrument racks loadable with `[path] rack/load <id>`:
- **[jam_session.sk](racks/jam_session.sk)** — Multi-rack song conductor demo loading `909_kit`, `acid_bass`, `poly_pad`, and `polymetric_arp`.
- **[909_kit.sk](racks/909_kit.sk)** — Classic 909-style drum rack.
- **[acid_bass.sk](racks/acid_bass.sk)** — Resonant 303-style acid bass rack.
- **[poly_pad.sk](racks/poly_pad.sk)** — Polyphonic pad rack using `/pg` and `/pp`.
- **[polymetric_arp.sk](racks/polymetric_arp.sk)** — Polymetric arpeggiator rack (`rack/rate`).
- **[modular_ctr_demo.sk](modular_ctr_demo.sk)** — Inline multi-rack + Song Conductor example (`rack!`, `rack/track`, `rack/delay`, `rack/rate`, `song/*`).

## Featured Compositions & Showcases
- **[midnight_signal.sk](midnight_signal.sk)** — Original v7.3 flagship showcase (122 BPM E Minor / G Major, 56-bar / 7-scene electro-pop journey: procedural `gen!` drums, rubbery bouncy bass, bubbly ping-pong pluck, PWM pad, singing portamento lead, and stream/automation-driven Betty & Paul TTS vocal duet).
- **[i_feel_love.sk](i_feel_love.sk)**, **[moroder_groove.sk](moroder_groove.sk)**, **[rad-disco.sk](rad-disco.sk)**, **[holiday_club.sk](holiday_club.sk)** — Full sequencer tracks & disco arrangements.
- **[kontrol_808.sk](kontrol_808.sk)**, **[electric_sun.sk](electric_sun.sk)**, **[good_life.sk](good_life.sk)**, **[hammer_the_signal.sk](hammer_the_signal.sk)**, **[monster_groove.sk](monster_groove.sk)**, **[run_to_the_sun.sk](run_to_the_sun.sk)** — Full synth & beat showcases.
- **[algorave-live.sk](algorave-live.sk)** — Livecoding workflow & scene-switching demo ([live-jam-guide.md](live-jam-guide.md)).

## Engine & Feature Demos
- **[v7_granular_eltro.sk](v7_granular_eltro.sk)** & **[v7_tts_eltro.sk](v7_tts_eltro.sk)** — v7.x granular time-stretch / pitch-shift and formant TTS demos.
- **[gen-drum-demo.sk](gen-drum-demo.sk)** & **[gen-synth-demo.sk](gen-synth-demo.sk)** — Physical modeling / offline sample DSL (`gen!`, `ksynth`) showcases.
- **[v6_recipes_showcase.sk](v6_recipes_showcase.sk)** & `v6_*.sk` — Sound design recipes (FM ratios, envelopes/LFOs, filters, chorus/reverb).
- **[mod-to-skode.md](mod-to-skode.md)** — Tracker-to-Skode conversion notes.
