# SK3 Container Design Brainstorm (386-Style Virtualization)

- **Target Baseline:** `sk3 v5.2.0` (`VERSION`, commit `7ca25a0` on `main`)
- **Status:** Design brainstorm / architectural note for discussion (not yet implemented)
- **Goal:** Enable collision-free loading, live-jamming, and recombination of independent `.sk` kits, synth racks, pattern banks, and songs inside a single running `sk3` engine without breaking zero-allocation real-time audio invariants.

---

## 1. The Problem Today

In `sk3 v5.2.0`, `.sk` scripts hardcode global physical indices (`v0..v27`, `y0..y16`, `w100..w126`, `/SS 0..14`, `auto! 1..3`, `DL 1..4`, `scene_define 0..10`), plus global `V` (master volume) and `M` (master BPM).

Consequences for modular livecoding / multi-deck jamming:
1. Loading two `.sk` modules together causes silent slot collisions on voices, patterns, wavetables, streams, and scenes.
2. There is no per-module voice/pattern budget, mute, gain trim, or clean unload.
3. Global `seq_active_scene` and `seq_lane_pattern[SCENE_LANES]` (`src/seq.h`, `src/seq.c`) mean switching scenes in one module stops lanes owned by another.
4. `V` and `M` inside a loaded module overwrite the room's master volume and BPM.

---

## 2. Current Engine Anchor Points (Real Codebase Map)

Agents evaluating or prototyping this design should inspect these exact files/symbols:

* **Parser / Session Context — [`src/skode.h`](../../src/skode.h#L156-L181):**
  `struct skode_s` (`skode_t`) already acts as a per-session/per-client control block holding `voice`, `pattern`, `step`, `stack` (`voice_stack_t`), `parse` (`ands_t *`), `vocab` (`struct skode_vocab *`), `string_slot[][]`, and `log`.
  * *Key insight:* `skode_t` already isolates parser cursors and macros (`vocab`), **but** numeric IDs emitted by commands index straight into global physical arrays.
* **Sequencer, Patterns & Scenes — [`src/seq.h`](../../src/seq.h#L121-L160), [`src/seq.c`](../../src/seq.c#L1080-L1220):**
  * `SCENE_MAX` (`2048`), `SCENE_LANES` (`8`), `seq_scene_t` (now includes `char text[SCENE_TEXT_MAX]`).
  * Global scene state: `seq_scenes[SCENE_MAX]`, `seq_active_scene`, `seq_pending_scene`, `seq_lane_pattern[SCENE_LANES]`, `seq_scene_loop_counter`.
  * Scene operations: `seq_scene_define`, `seq_scene_cue`, `seq_scene_now`, `seq_scene_stop`, `seq_scene_chain`, `seq_scene_copy`, `seq_scene_text_set`/`get`.
* **Sequencer & Step Opcodes — [`schema/opcodes/seq/`](../../schema/opcodes/seq/), [`src/skode-words-system.c`](../../src/skode-words-system.c#L162-L245):**
  * `scene_define.def`, `scene_show.def`, `scene_text.def` (`st`), `scene_cue.def`, `scene_now.def`, `scene_chain.def`, `scene_copy.def`.
  * Bulk/templated step assignment: `X:` (`skode_exec_x_range`), `X>` (`skode_exec_x_data`), plus `fmt` (`string_format`) and `/SS` / `/SG` (`skode_stream_gen` in `src/skode.c`).
* **Reference `.sk` Examples in [`demos/`](../../demos/):**
  * [`demos/algorave-live.sk`](../../demos/algorave-live.sk) — Launchpad using `gen!`, `wt`/`vt`/`yt`/`st`, `scene_show`, `X:`, `X>`, `/SS`, `/SG`, `N<semi>,<cents>`, `y<n> zq 1/0`.
  * [`demos/kontrol_808.sk`](../../demos/kontrol_808.sk) — Complex 80-bar `y0` conductor track running >8 simultaneous patterns (`y1..y11` + `y14`), voice slaving (`G`/`H`, `>`), ring mod (`XM`), FM (`FF`/`FB`/`F`), poly pool (`/pg`, `/pp`), and `ce 99` responder.

---

## 3. Core Idea: 386-Style Segment / Container Virtualization

Model containers like **386 memory segments (`base` + `limit`)**, decoupled from `skode_t` so **a single user `ctx` can switch between multiple mounted containers** (like switching segment registers / racks in a live set):

```c
typedef struct {
  int active;
  char name[32];
  uint16_t voice_base,   voice_limit;    // slice of physical voices (up to 256)
  uint16_t pattern_base, pattern_limit;  // slice of physical patterns
  uint16_t wave_base,    wave_limit;     // user wavetable slice (e.g. >= 100)
  uint16_t stream_base,  stream_limit;   // slice of /SS /SG streams
  uint16_t scene_base,   scene_limit;    // slice of seq_scenes[]
  uint16_t auto_base,    auto_limit;     // slice of auto! definition registry
  uint16_t ce_base,      ce_limit;       // slice of user control event IDs (ce / /ceb)
  uint16_t evt_base,     evt_limit;      // slice of precompiled e> / e! FX slots
  uint16_t pool_base,    pool_limit;     // slice of /pg /pp polyphonic pool IDs

  // Symbolic isolation
  struct skode_vocab *vocab;             // container macro namespace (parent = global root vocab)

  // Per-container mixer, clock, and scope/recording routing
  float gain_db;
  int muted;
  float rate_scale;                      // e.g. 0.5 (half), 1.0, 2.0 (double)
  int track_id;                          // -1 = master only, >=0 = scope/rec track

  // Scoped scene runtime (replaces single global active_scene when containerized)
  int active_scene;
  int pending_scene;
  int scene_stop_pending;
  int scene_loop_counter;
  int lane_pattern[SCENE_LANES];
} sk_container_t;
```

In `skode_t` (`src/skode.h`):
```c
int container_id;   // -1 = raw global physical mode (100% backward compatible)
                    // 0..N-1 = virtualized through containers[container_id]
```

### Translation Strategy: Load/Compile-Time vs. Runtime MMU
* **Phase 1 (Recommended first): Load/Compile-Time Relocation (Linker model)**
  * Translate virtual IDs (`v`, `y`, `w >= 100`, `/SS`, `/SG`, `scene_*`) into physical IDs via `sk_xlat_voice(ctx, virt_v)` etc. at parse/compile time (`base + virt`, rejecting `virt >= limit`).
  * Compiled `event_program_t` steps store physical IDs → **0 cycles of overhead on the audio thread**, zero `malloc`, `sk3` opcode dispatch remains untouched.
* **Phase 2 (Optional): Runtime Page Table (`voice_map[virt] -> phys`)**
  * Enables live cross-container patching (e.g. pointing Container A's pattern `v5` at Container B's physical synth without recompiling steps).

---

## 4. Critical Design Rules & Edge Cases

1. **Cross-Voice References Must Translate Locally:**
   Voice-to-voice links (`G`, `H`, `>`, `XM`, `C`, `F`, `/pg`, `/pp`) must pass through `sk_xlat_voice(ctx, v)`.
   * **ROM wavetables stay global:** Built-in waveforms (`w0..w99`) remain unmapped so every container can still access PolyBLEP/ROM waves (`w0..w16`, `w82..w99`), while user `gen!`/`vox!`/`k>w` slots (`w100+`) map into `wave_base..`.
   * **Delay buses (`r`, `ds`, `DL`, `DD`, `DP`):** Decide whether buses stay global (shared room FX) or use a hybrid split (shared room buses + optional `bus_base` / `bus_limit` so two modules don't overwrite each other's `DS`/`DL` tap timings).
   * **Automation (`auto!` / `aa`):** Per-voice lanes follow `sk_xlat_voice`, while the `auto! <def>` definition ID must translate through `auto_base` / `auto_limit` at both `auto!` and `aa`.
   * **`gen!`, `vox!`, `tts!`, and `ksynth` (`k!` / `k>w`):** These render offline into user wavetable slots (`w100+`), so translating `w100+` through `wave_base` / `wave_limit` isolates all four automatically.
   * **Precompiled Macro FX (`e>` / `e!`):** Translate slot indices via `evt_base` / `evt_limit`. Because `[...]` compiles under `ctx->container_id`, voices inside `event_program_t` are already physical—zero RT overhead.
   * **Vocabularies (`skode_vocab` in `src/skode.h`):** Give each container its own `vocab` (falling back to the root `vocab` as parent) so `[play]`, `[drop]`, or patch macros never collide across loaded modules.
   * **Polyphony Pools (`/pg`, `/pp`, `pn`, `pr`):** Slice pool IDs via `pool_base` / `pool_limit` and translate prototype/backing voice ranges through `sk_xlat_voice` so two modules using pool `0` don't collide.

2. **Volume (`V`) and Tempo (`M`) Semantics:**
   * **Tempo (`M`) stays one global master clock** so all live-jamming containers stay phase-locked. Inside a container (`container_id >= 0`), `M` in a loaded `.sk` file should be ignored (or advisory) so loading a 136 BPM rack into a 130 BPM set does not hijack the room clock.
   * **Master `V` stays global** as the DAC/headroom ceiling. Inside a container, `V` either maps to that container's `gain_db` trim or is guarded, with per-container channel faders (`ctr_gain`, `ctr_mute`) applied in the mix.

3. **Scenes Under Containers:**
   * Replace the single global `seq_active_scene` / `seq_lane_pattern[8]` bottleneck with per-container scene runtime state (`active_scene`, `pending_scene`, `lane_pattern[8]`), all ticked by the shared global bar clock.
   * Switching scenes in `ctr 0` starts/stops only `ctr 0`'s physical patterns (`pattern_base .. pattern_base + pattern_limit`).
   * `scene_show` inside `ctr 0` prints only `ctr 0`'s scenes with virtual IDs (`0, 1, 2...`) and `st` labels; `ctr -1` acts as the global/meta-conductor.

4. **Recording & Scope IPC (`src/scope-ipc.h`):**
   * Recording and `scope_ipc` remain global output/bus infrastructure, **not** virtualized per container—but binding a container to a track (`track_id >= 0`) lets it call `scope_ipc_track_metadata_set(track, c->name, c->gain_db)` so `skope2` and multi-track WAV export label each rack automatically.

5. **Control Plane (`ce`, `/ceb`, `/cer`, `?ce!`):**
   * `/cer 1` stays one global background dispatch thread, while user event IDs (`ce <id>`, `/ceb 4 <id>`) translate through `ce_base` / `ce_limit` so two modules using `ce 0..9` or `ce 99` don't collide.
   * **Responder context binding:** `/ceb` should capture the registering `container_id` (and `vocab`), so when the dispatcher fires a responder asynchronously, commands inside it resolve against the *owning* container rather than whatever `ctr` the REPL cursor is currently on.
   * **`ctr_free <id>`** clears that container's `/ceb` bindings so unloaded modules don't leave dangling responders.

6. **MIDI & Audio Inputs:**
   * **Audio input (`-i`):** Hardware audio input remains a **global physical bus** (like DAC out and `V`). Any container voice can read from the global input bus, while its processing/gain/mute stays scoped to its container.
   * **MIDI input (`src/midi.c`):** Hardware MIDI ports stay global, while **MIDI channel (`1..16`) / CC routes map to a target `container_id`** (e.g. Ch 10 → `ctr 0` drum kit, Ch 1 → `ctr 1` synth rack/pool). `ctr_free <id>` cleanly detaches that container's MIDI bindings.

7. **Resource Ownership & Lifecycle (`ctr_free`, Not Automatic GC):**
   * `src/synth-alloc.c` allocates flat arrays once at `synth_init()` (no RT `malloc`/`free`), and `polyphony.c` handles stealing only inside `/pg`/`/pp` pools.
   * **Avoid automatic runtime GC:** Idle voices or stopped patterns (`y3 z0`) may simply be waiting 32 bars for a live `y3 zq 1` cue; auto-reaping "unused" slots would break live sets.
   * **Use an Arena / Bitmap Free-List instead:** Track physical slot ownership via static `voice_owner[]`, `pattern_owner[]`, `wave_owner[]`, and `auto_owner[]` arrays/bitmaps. `ctr!` claims free slots; `ctr_free <id>` halts that container's patterns, silences/resets its voices and user waves, and returns its slots deterministically.

8. **Proposed REPL Surface:**
   * `ctr! <id> <voices> <patterns> <waves> <streams> [name]` — allocate/define container slice
   * `ctr <id>` — switch active container for current `ctx` (`ctr -1` = global/raw)
   * `ctr?` — list active containers and their physical slice allocations
   * `ctr_gain <id> <db>` / `ctr_mute <id> <0|1>` / `ctr_stop <id>` / `ctr_free <id>` — per-container controls
   * `ctr_track <id> <track>` — bind container to a scope/recording track
   * Existing `/ls` (`load script`) works unchanged inside whichever `ctr` is currently active.

---

## 5. Open Questions for Future Design Sessions

1. Should `scene_limit` default to e.g. `16` per container from `SCENE_MAX` (`2048`), and how should `yp` (master pattern sync) interact when two containers have different bar lengths?
2. Should `ctr -1` global meta-scenes be able to cue `(ctr0_scene, ctr1_scene)` pairs together on a downbeat?
3. Before building C containers, is a pure `.sk` **Slot-Contract** (`kits/` = `v0..v7`, `synths/` = `v8..v15`, `grooves/` = `y0..y7` + `fmt` templates) worth prototyping first to validate the live-jam workflow?
