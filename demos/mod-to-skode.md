# Tracker Module Playback & Conversion (mod-to-skode)

`mod-to-skode` is a companion compiler and runtime front-end that translates classic ProTracker, FastTracker, and ScreamTracker modules into idiomatic, human-readable Skode sequence scripts and packages.

---

## 1. Showcase & Web Replayer

The full web-based player and converter is hosted at:
- **Repository**: [https://github.com/octetta/mod-to-skode](https://github.com/octetta/mod-to-skode)
- **Live Web Player**: Available via GitHub Pages on the `mod-to-skode` repository.

---

## 2. Universal Automation Integration

`mod-to-skode` leverages the `sk3` Universal Automation runtime (v4.1.0+) to replace CPU-heavy sub-row tick records with smooth continuous parameter sweeps:
- **Lane 0 (`auto! 100`)**: Portamento ramps and pitch slides (`bend`).
- **Lane 1 (`auto! 101`)**: Continuous volume fades and slides (`amp`).

By decoupling continuous sweeps from discrete sequencer ticks, song script size is decimated by over 60% while achieving analog-smooth portamento and volume curves.
