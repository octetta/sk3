# SK3 6.1 Implementation Roadmap

This roadmap sequences the container architecture from `docs/CONTAINER_ARCHITECTURE.md` into small, reviewable, testable increments. Each phase preserves C99 portability, native + WASM compatibility, existing opcode numbers, and `container_id = -1` legacy script behavior.

## Progress Tracker
- [x] **Phase A:** Architecture & Audit (`docs/CONTAINER_ARCHITECTURE.md`, `docs/ROADMAP_6.1.md`)
- [x] **Pre-Phase B:** `pwm_mod_osc` polyphony remap fix + lock-free pattern snapshot publication
- [x] **Phase B:** Minimal Vertical Slice (voices + patterns + `vocab` + `gain_db`/`muted` + `ctr*` + tests)
  - *Turn 1 done (`865afcf`):* `src/container.h`/`src/container.c`, `skode_t.container_id/gen`, `vocab` macro promotion isolation, and `ctr!`/`ctr`/`ctr?`/`ctr_gain`/`ctr_mute`/`ctr_stop`/`ctr_free` REPL words.
  - *Turn 2 done (`dce2680`):* Voice/pattern ID translation (`v`, links, `y`, `x*`, `z*`, `$N` runtime) + `gain_db`/`muted` in `synth_capture()` + lock-free `skred_container_snapshot()` + dual-container isolation tests.
- [x] **Phase C1:** User Wavetables (`w >= 100`) — `w_map[]` + `s_wave_owner[]`, ROM `w0..w99` global, `wave.def` + `skode-loader.c` + `skode-words-dsp.c` translation, `wave_free_one` cleanup on `ctr_free`.
- [x] **Phase C2:** Streams (`&N`, `/SS`, `/SG`, `/SC`, `/SM`, `/SP`) & Variables (`$N`, `=`, `pattern_loop`) — per-container `var_bank[128]` + `s_map[128]` into `s_stream_pool[512]`, runtime resolution in `skode-event.c` & `seq.c`, cleanup on `ctr_free`.
- [x] **Phase C3:** Per-container Scenes (ESQ-1 Sequence) & Global Song / Conductor — `scene_map[128]`, per-container `active_scene`/`pending_scene`/`lane_pattern[8]`, `seq_scene_*_ctr`, and global `song_step`/`song_chain`/`song_now`/`song_cue`/`song_stop`/`song_show`.
- [x] **Phase C4:** Automation Defs (`auto!`, `aa`, `def?`) & Precompiled Macros (`e>`, `<e`, `e!`, `e?`, `eR`, `eRR`, `/cex`, `>u`) — `auto_map[256]` + `auto_registry_unregister()`, heap-backed `evt_map[128]` / `s_evt_pool[256]` with `sk_container_evt_*`, container-aware `skode_compile_program_ctr()` in `e>`/`e!`/`eR`/`eRR`, and cleanup on `ctr_free`.
- [x] **Phase C5:** Polyphony Groups & Pools (`/pg`, `/pp`, `pn`, `pr`, `pb`, `/pm`, `/pg!`, `/pp!`, `?pg`, `?pp`) — `pg_map[32]` / `pp_map[32]` (`SKRED_POLY_GROUP_MAX`/`POOL_MAX = 32`), container voice bounds validation on `/pg` & `/pp`, compile-time + runtime relocation of `pn`/`pr`/`pb`, and cleanup via `skred_poly_free_pool()`/`skred_poly_free_group()` on `ctr_free`.
- [x] **Phase C6:** Control-Event Responders (`ce`, `/ceb`, `/cex`, `/ce!`) & MIDI Routes (`/mv`, `/mp`, `/mb`, `/mvd`, `/mpd`, `/mC`, `/mbd`, `/mbC`) — container-tagged responder/route/binding tables (`container_id`, `container_gen`), container-scoped `skode_consume` dispatch context, voice/pool target translation on `/mv`/`/mp`, and cleanup on `ctr_free`.
- [x] **Phase C7:** Delay Buses (`ctr_delay`) & Track Binding (`ctr_track`) — `sk_container_set_track()` routes all container voices (`sv.record[]`) to a stem track `1..4`, `sk_container_claim_delay()` / `s_delay_owner[4]` gives exclusive delay-bus ownership enforced in `stage_voice_delay_send_and_sum()`, and `ctr_free` clears/releases claimed buses.
- [x] **Phase D:** Transactional `.sk`/`.zip` packages (`ctr_load`, `ctr_begin_load`/`ctr_commit`/`ctr_rollback`, `#!ctr` manifest), `ctr_rate` (`rate_scale`), and modular demo (`demos/modular_ctr_demo.sk`)
- [x] **Phase E:** Full C + WASM Inspect/Cue/Edit-Apply API (`skred_container_*`, `skred_song_*`, `skred_pattern_edit_*` in `src/api.h`/`src/api.c` + `wasm/mkwasm` exports); `skred-web` UI consumes these exports in its separate repo.

---

## Phase A: Architecture & Audit (Complete)
- Deliverables:
  - `docs/CONTAINER_ARCHITECTURE.md` (resource ownership inventory, ID/reference audit, 4-layer model, hybrid virtualization, ESQ-1 Track/Sequence/Song mapping, structured UI API)
  - `docs/ROADMAP_6.1.md` (this roadmap + vertical slice + acceptance test plan)

---

## Pre-Phase B: Real-Time & Link Hygiene (Small Prerequisite PR)
Before adding containers, fix two pre-existing issues uncovered in the 6.0.4 audit:
1. **`pwm_mod_osc` polyphony cloning bug (`src/polyphony.c:79-94, 127`):** Include `sv.pwm_mod_osc` in `remap_dependencies()` so PWM-modulated prototypes clone accurately across polyphony instances.
2. **Lock-free pattern publication (`src/seq.c`):** Replace `simple_mutex_trylock(&seq_edit_mutex)` in `do_pattern()` with atomic pointer publication of immutable pattern step snapshots + epoch-based retirement on the control thread, eliminating skipped sequencer ticks under concurrent edits or UI polling.

---

## Phase B: Minimal Vertical Slice (Prove Isolation End-to-End)

### Scope
The smallest change set that proves true resource isolation, deterministic unloading, and backward compatibility:
1. **Engine Structures (`sk_container_t`):**
   - `id`, `generation`, `state` (`FREE`, `ACTIVE`, `UNLOADING`), `name[32]`
   - Bitmap/pool allocation + `v_map[]` (voices) and `p_map[]` (patterns)
   - Per-container `gain_db` and `muted` applied in `synth_capture()` (`src/synth.c`)
   - Per-container `skode_vocab_t *vocab` (parent = global root)
2. **Session Context (`skode_t`):**
   - Add `int container_id` (default `-1` = legacy global mode) and `uint32_t container_gen`
3. **Translation:**
   - Translate `v`, voice-to-voice links (`G/H/HS/A/C/F/XM/PW`, `>`, `S`), `y`, `x`/`xd`/`xr`/`xa`, `z`/`zq`/`zm`/`Y`/`pc` for literals at parse/compile time and for `$N` (`voice_var`) at runtime via `(container_id, container_gen)`.
4. **REPL & C API:**
   - `ctr! <id> <voices> <patterns> [name]`, `ctr <id>`, `ctr?`, `ctr_gain <id> <db>`, `ctr_mute <id> <0|1>`, `ctr_stop <id>`, `ctr_free <id>`
   - C API: `skred_container_create`, `skred_container_free`, `skred_container_snapshot` (lock-free), `skred_container_cue_pattern`
5. **Deterministic Unload:**
   - `ctr_free` bumps `generation`, stops container patterns, gates off & resets container voices, purges matching `(container_id, old_gen)` events from `seq_q`, destroys `c->vocab`, and returns voice/pattern slots.

### Phase B Acceptance Tests (`tests/container_tests.c` + `ab_patch_tests`)
- **Resource Isolation:** Load two modules both using `v0` and `y0`; verify distinct physical voices, independent pattern data, and independent `z1`/`z0` playback.
- **Cross-Voice Links:** Verify `F`, `XM`, `G` inside Container 1 resolve only within Container 1.
- **Capacity & Rollback:** Reject a `ctr!` / load exceeding `voice_max` or `PATTERNS_MAX` with zero leaked slots.
- **Safe Unload & Stale Generation:** Stop/unload Container 0 while Container 1 keeps playing; verify Container 0's voices are silent, its `seq_q` events do not fire on reclaimed slots after reload, and stale `(id, old_gen)` handles are rejected.
- **Backward Compatibility:** Run existing `skode_state_tests` and `ab_patch_tests` unchanged in `container_id = -1` mode with identical audio hashes.

---

## Phase C: Complete Resource Virtualization (Ordered Rollout)

Expand virtualization one resource class at a time, adding ownership, allocation, translation, validation, unload cleanup, and unit tests for each:

1. **User Wavetables (`w >= 100`):** Keep `w0..w99` global ROM/utility; pool + `w_map[]` for `w100+` (`/w`, `/ws`, `/d`, `/r`, `k>w`, `tts!`, `/render`, `WL`, `ca/cc/VC`).
2. **Streams (`&N`, `/SS`, `/SG`, `/SC`, `/SM`, `/SP`) & Variables (`$N`, `=`, `pattern_loop`):** Per-container stream pool + per-container `var_bank[128]` (so `$0` and `pattern_loop` never collide).
3. **Scenes (ESQ-1 Sequence Layer) & Global Song/Conductor:**
   - Move `active_scene`, `pending_scene`, `lane_pattern[8]`, `scene_loop_counter`, and `scene_map[]` into `sk_container_t`.
   - Implement the global **Song / Conductor** (`sk_song_step_t`) coordinating multi-container scene cues with repeat counts and quantized transitions.
4. **Automation Defs (`auto!`, `aa`) & Precompiled Macros (`e>`, `e!`, `eR`, `eRR`):** Pool + `auto_map[]` / `evt_map[]`; verify `SKODE_OP_AUTO_ATTACH` uses a fixed RT-safe pool (no `malloc`).
5. **Polyphony Groups & Pools (`/pg`, `/pp`, `pn`, `pr`, `pb`):** Pool + `pool_map[]` + `group_map[]`, backing voices claimed from container's voice pool; `ctr_free` releases held notes/pools.
6. **Control-Event Responders (`ce`, `/ceb`, `/cex`) & MIDI Routes (`/mv`, `/mp`, `/mb`):** Capture `(container_id, container_gen, vocab)` on bind; auto-invalidate and purge on `ctr_free`.
7. **Delay Buses (Optional Private Bus Claim) & Track Binding (`ctr_track`):** Shared room buses `1..4` by default, optional private bus allocation, and `scope_ipc_track_metadata_set` on track bind.

---

## Phase D: Musical Content, Transactional Packages & Live Performance
- Transactional `.sk` / `.zip` container loading (`ctr_begin_load` / `ctr_commit` / `ctr_rollback`).
- Optional container manifest declaring resource budgets and dependencies.
- Per-container `rate_scale` derived cleanly from `master_tick` for polymetric decks.
- Curated container-ready drum kits, synth racks, generative modules, and Song arrangements in `demos/`.

---

## Phase E: Embedding API & `skred-web` Playground
- Full C + WASM structured API:
  - Lock-free `skred_container_snapshot` & `skred_container_pattern_snapshot` (Inspect).
  - Context-free `skred_container_cue_scene`, `skred_container_cue_pattern`, `skred_container_set_gain/mute` (Click/Start/Stop/Cue).
  - Transactional `skred_pattern_edit_begin/commit/abort` (Edit/Apply).
  - Dirty/generation counters & `(container_id, container_gen)`-tagged control events.
- Update `skred-web` Grid & Mixer UI to display per-container racks, scenes, patterns, and Song cues without text scraping.

---

## Verification & Real-Time Safety Plan
Real-time safety will **not** be claimed from source inspection alone:
- **Static:** Schema bounds checks (`test_schema_bounds`), C99 `-Wall -Wextra -Werror`, native + Emscripten WASM builds.
- **Runtime Sanitizers & Stress:** ASan/UBSan + TSan on concurrent control/audio stress tests (repeated load, live edit, mute, cue, unload).
- **RT Allocation/Lock Verification:** Wrap or instrument `malloc`/`calloc`/`free` during audio callback execution in a dedicated headless test to assert 0 allocations, 0 frees, and 0 blocking mutex waits on the audio thread.
- **Audio Regression:** `ab_patch_tests` hash invariance for `container_id = -1` and multi-container isolation render tests.
