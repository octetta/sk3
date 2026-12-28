# Companion Projects Upgrade Roadmap (Post-7.0.0)

This roadmap tracks bringing **mod-to-skode**, **sid-to-skode**, and the **skode** editor/notebooks up to `sk3` `v7.0.0`.

---

## 1. Shared Baseline (All Three Projects)

1. **Sync `SKRED_VERSION` & WASM runtime to `7.0.0`**:
   - Replace vendored `skred_api.wasm` / `skred_worklet_processor.js` (and `SKRED_VERSION` in `mod-to-skode` and `sid-to-skode`) with the `7.0.0` builds from `bash wasm/mkwasm`.
   - Re-verify any hardcoded opcode IDs or Skode aliases against [reference/REFERENCE.md](../../reference/REFERENCE.md) and [reference/bop.md](../../reference/bop.md).
2. **Adopt `skred_player.wasm` where appropriate**:
   - Use `skred_audio.wasm` when live Skode evaluation is needed, and `skred_player.wasm` for lightweight `.skb` playback cards.

---

## 2. `mod-to-skode` (Gleam + Python `mod2skode.py` + Vite)

1. **Runtime sync**: Update `SKRED_VERSION` and the Vite `public/`/`vendor/` WASM worklet assets to `7.0.0`.
2. **Verify `auto!` & `scene_*` output**: Re-test `auto! 100` (portamento/pitch) and `auto! 101` (volume slides) plus scene transitions and transport pause/resume/panic behavior against `7.0.0`.
3. **Add `.skb` Cartridge Export**:
   - In CLI/Python (`mod2skode.py`): add an `--export-skb` option (calling `sk3 --export-skb`) so converted MOD/XM/S3M tunes can be emitted directly as `.skb` cartridges.
   - In the Vite web UI: add an "Export `.skb`" action alongside `.sk` export so converted modules can run in [player-card.html](../../wasm/player-card.html) or `sk3` racks (`ctr/load`).

---

## 3. `sid-to-skode` (Gleam + C `c_src` + Vite)

1. **Runtime sync**: Update `SKRED_VERSION` and vendored WASM/worklet files to `7.0.0`.
2. **Audit against [sid-enhancements.md](../sid-enhancements.md)**:
   - Re-test `scene_define` (>255 patterns), `scene_chain` step lengths (`yl`), and `pause`/`resume` against `7.0.0`.
   - Check `auto!` profile reuse/compactness on large tunes (`delta.sid`, `commando.sid`).
3. **Add `.skb` Cartridge Export**:
   - Expose `.skb` export from the converter so C64 tunes can run as compressed `SKBZ` cartridges in `skred_player.wasm` or as isolated voices inside `sk3` racks.

---

## 4. `skode` (Gleam Editor & Notebooks)

1. **Update AudioWorklet / Host Bridge**:
   - Align with `7.0.0` [skred_worklet_processor.js](../../wasm/skred_worklet_processor.js) message types (`cmd`, `script`, `midi`, `seq_snapshot`, `rack_action`, `scope_tap`).
2. **Expose `7.0.0` Language & Rack Features**:
   - Update autocomplete/help metadata from `7.0.0` `REFERENCE.md` (including `[RT]`, `[IMM]`, `[RT/IMM]` tags).
   - Add notebook/editor support for multi-container racks (`rack!`, `ctr/load`) and `.skb` cartridge export.
