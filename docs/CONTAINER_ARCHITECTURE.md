# SK3 6.1 Container Architecture

- **Baseline Inspected:** `sk3 v6.0.4` / `v6.0.5` (`src/`, `schema/`, `tests/`)
- **Prior Brainstorm Reviewed:** `docs/design-notes/container-design-brainstorm.md` (written against `v5.2.0`)
- **Status:** Phase A Architecture & Audit Deliverable (design specification; no runtime implementation yet)

---

## 1. Executive Summary & Core Answer

**Can `sk3` evolve into an engine where independently authored musical containers coexist, perform, and recombine in real time while preserving its small deterministic C99 core and expressive Skode environment?**

**Yes.** The current codebase already has three strong foundations:
1. A zero-allocation audio-thread DSP core (`synth-alloc.c`, `synth-state.h` SoA layout, `skred_global_engine`).
2. A precompiled pattern step VM (`event_program_t`, `opcode_event_t` in `src/seq.h`) that separates text parsing from audio-thread dispatch.
3. A session-scoped dictionary lookup abstraction (`skode_vocab_t` in `src/skode-dict.h`, `ctx->vocab` in `src/skode.h`).

However, **nearly all musical resources in `6.0.4` are flat process-global arrays indexed by raw physical integers**, and **`seq_edit_mutex` (`src/seq.c`) is currently a single global lock tested via `simple_mutex_trylock` on the audio thread**. Reaching a true container architecture requires:
- Separating **Engine-Global**, **Container-Owned**, **Session/Context (`skode_t`)**, and **External I/O** layers.
- Replacing uniform 386-style contiguous `base + limit` slices with a **hybrid allocation model**: contiguous aligned voice blocks where SIMD/polyphony benefits, and **bitmap/pool ownership tables with virtual-to-physical translation maps** for patterns, scenes, wavetables, streams, automation defs, precompiled macros, polyphony pools, and control-event IDs.
- Making **per-container Sequence/Scene state** first-class and designing a **Song / Conductor** layer (aligned with the Ensoniq ESQ-1 Track / Sequence / Song model) above containers.
- Exposing a **handle-addressed, lock-free Inspect / Cue / Edit-Apply embedding API** so UIs like `skred-web` never have to scrape ASCII logs or mutate REPL cursor state.

---

## 2. Current `6.0.4` Execution & Threading Model (Verified)

### 2.1 Initialization & Memory Lifecycle
- `synth_init(int vc)` (`src/synth.c:68`) initializes `skred_global_engine` (`skred_engine_t` in `src/synth-state.h:286-315`) and calls `synth_alloc_voices()` and `synth_alloc_waves()` (`src/synth-alloc.c`) once.
- `sv` (`synth_voices_t`) and `sw` (`synth_waves_t`) are macros aliasing `skred_global_engine.sv` and `skred_global_engine.sw` (`src/synth-state.h:320-321`).
- `synth_config.voice_max` is rounded up to `VOICE_ALIGN` (4), hard-capped at `VOICE_MAX_HARD_LIMIT` (`256`, `src/synth-config.h:41`).

### 2.2 Audio Callback Path
In `internal_synth_process()` (`src/api.c:1522-1565`):
1. Begins recorder/scope capture blocks (`recorder_begin_block`, `scope_ipc_begin_block`).
2. Loops sub-blocks up to the next sequencer boundary:
   - Calls `seq(now, event_cb, pattern_cb)` (`src/seq.c:660`) and `seq_next_boundary()`.
   - `seq()` drains queued `event_t` items (`queue_get_filtered`) and calls `do_pattern(now, program_cb)` (`src/seq.c:309`).
   - `program_cb` executes compiled `event_program_t` ops (`skode_execute_program_state` in `src/skode-event.c`).
   - Calls `synth_capture(&skred_global_engine, ...)` (`src/synth.c`) to render voices, automation (`auto_runtime_step_env_block`, `auto_runtime_process_updates`), delay/chorus/reverb buses, master volume, and track capture.

### 2.3 Pre-Existing Real-Time Contention Finding (`seq_edit_mutex`)
- `do_pattern()` (`src/seq.c:311`) and `seq_next_boundary()` (`src/seq.c`) call `simple_mutex_trylock(&seq_edit_mutex)`. If the control thread or UI inspection API (`skred_pattern_state`, `skred_pattern_step_count`, `skred_pattern_get_step` in `src/api.c:939-995`) holds `seq_edit_lock()`, **`do_pattern()` immediately returns and skips the sequencer tick** (`@early_exit`).
- Under multi-container live editing + high-frequency UI polling, a single global `seq_edit_mutex` will cause noticeable sequencer tick jitter/drops. This is a pre-existing locking concern that should be resolved cleanly (via per-pattern/atomic publication + lock-free UI reads) rather than buried inside a container refactor.

---

## 3. Resource Ownership & Reference Audit

| Resource Class | Current Storage | ID Range | Current Scope | Referenced By | Resolution Phase | Mutated While Playing? | Explicit Lifecycle? | Shareable? | Virtualizable? | Unload Impact (Today) |
|---|---|---|---|---|---|---|---|---|---|---|
| **Voices (`sv`)** | `skred_global_engine.sv` SoA (`synth-state.h`) | `0 .. voice_max-1` (cap 256) | Engine-global | `skode_t.voice`, `event_program_t`, `G/H/HS/A/C/F/XM/PW`, `poly_pool_t`, `sampling.source_voice` | Compile (`vN`), Runtime (`v$N`, links) | Yes | Init/Free only (`S` resets wave) | Cross-voice mod only if explicit | Yes (aligned slice or bitmap) | Voices keep sounding forever unless gated/reset |
| **Patterns (`seq_*`)** | `seq_storage[]`, `seq_state[]`, `seq_pending_state[]`, `seq_modulo[]`, `seq_mute[]` (`seq.c`) | `0 .. PATTERNS_MAX-1` (4096) | Engine-global | `skode_t.pattern`, `seq_scenes[]`, `seq_master_pattern_idx`, `z/zq/zm/pc/Y` | Execution (`x`, `pc`, `Y`) & Runtime (`z`, `zq`, `zg`) | Yes (`seq_edit_lock`) | `Y` resets; no alloc/free | No (must isolate) | Yes (pool + ID map) | Continues running/looping |
| **Steps (`seq_step_t`)** | `seq_storage[p].steps[]` (`seq.c:28-36`) | `0 .. STEP_MAX-1` (4096) | Owned by Pattern `p` | `x`, `xd`, `xr`, `xa`, `<x`, `zg`, `-j` | Compile on `x*`; Runtime on step | Yes (`realloc` on control thread) | Freed on `pattern_reset` | No | Follows Pattern `p` | Freed with pattern |
| **Scenes (`seq_scenes`)** | `seq_scenes[SCENE_MAX]`, `seq_active_scene`, `seq_pending_scene`, `seq_lane_pattern[8]` (`seq.c:70-75`) | `0 .. SCENE_MAX-1` (2048), 8 lanes | Engine-global (single active scene!) | `scene_define/now/cue/chain/copy/text` | Execution (`define`) & Runtime (`now`/`cue`) | Yes | Overwrite only | No (needs per-ctr + Song) | Yes (pool + per-ctr runtime) | Switching one stops all other lanes |
| **Wavetables / Samples (`sw`)** | `skred_global_engine.sw` (`synth-state.h:251-280`) | `0..99` ROM/utility; `100..wave_table_max-1` user (`EXT_SAMPLE_000=300..1299`) | Engine-global (`sw`) | `sv.wave_table_index`, `/w`, `/ws`, `/d`, `/r`, `k>w`, `tts!`, `/render`, `WL`, `ca/cc/VC` | Execution (load) & Runtime (`w`, `VC`) | Yes (heap `data`, refcounted) | `refcount` / load overwrite | `0..99` ROM/utility YES; `100+` NO | `0..99` global; `100+` pool + map | User waves stay in `sw` until overwritten |
| **Streams (`global_stream`)** | `global_stream[128]` (`skode.h:154`) | `0 .. 127` | Engine-global | `&N` (`ands.h`), `/SS`, `/SG`, `/SC`, `/SM`, `/SP`, `?S`, `-j&N`, `-s&N` | Compile (`stream_mask`) & Runtime (`skode_stream_pull`) | Yes | Overwrite only | No | Yes (pool + ID map) | Stale stream state persists |
| **Global Variables (`global_var`)** | `global_var[ANDS_VAR_MAX]` (`skode.h:241`) | `0 .. 127` | Engine-global | `$N`, `=`, `*=`, `/=`, `a=`, `s=`, `=d`, `pattern_loop`, `-j$N`, `-s$N`, `v$N` | Parse (imm) / Runtime (`var_mask`, `voice_var`) | Yes | None | Optionally explicit; isolate by default | Yes (per-container var bank or map) | Cross-module `$0` collisions |
| **Automation Defs (`auto_registry`)** | `sk_auto` static registry (`sk_auto.h:67`) | `0 .. 255` (`uint16_t`; `0x8100|...` internal) | Engine-global | `auto!`, `aa`, `defs?`, `def?` | Execution (`auto!`) & Runtime (`aa`) | Yes | Overwrite | No (user defs) | Yes (pool + ID map) | User defs stay registered |
| **Automation Lanes & Env/LFO** | Per-voice 8 lanes (`AUTO_MAX_VOICES x 8`, `automation-def.h`) | Lanes `0..4` built-in, `5..7` extra | Owned by Voice `v` | `t/ft/pt/ct/wt`, `env/menv/lfo`, `aa/ad/as/ap/au/ar/av` | Runtime | Yes | `ad` / `sk3_env_reset_voice` | No | Follows Voice `v` | Must reset/detach on voice reclaim |
| **Precompiled Macros (`_skode_extra`)** | `_skode_extra[128]` + cached `event_program_t` (`skode.h:133`) | `0 .. 127` | Engine-global | `e>`, `<e`, `e!`, `eR`, `eRR`, `/cex`, `>u` | Compile (`e!` inlines) & Exec (`eR`) | Yes | Overwrite | No | Yes (pool + ID map) | Stale macros remain |
| **Vocabularies & Named Macros** | `skode_vocab_t` (`skode-dict.h`), `ctx->vocab` | Symbol names (`ATOM4` / string) | Global root or per-`vocab` | All Skode words + `[name]:body;` macros | Parse / Compile | Yes | `skode_dict_vocab_destroy` | Root shared; child isolated | Yes (per-container `skode_vocab_t` inheriting root) | Macros leak/collide across modules |
| **Polyphony Groups & Pools** | `skred_global_engine.poly_group[16]`, `poly_pool[16]` (`synth-state.h:309-310`) | `0 .. 15` each | Engine-global | `/pg`, `/pg!`, `/pp`, `/pp!`, `/pm`, `pn`, `pr`, `pb`, `/mv`, `/mp` | Exec (`/pg`, `/pp`) & Runtime (`pn/pr/pb`) | Yes | `skred_poly_reset` | No | Yes (pool + ID map; backing voices mapped) | Held notes/voices stay active |
| **Delay Buses (`delay_bus`)** | `delay_bus[DELAY_BUS_COUNT]` (`synth-delay.c:5`) | `1 .. 4` | Engine-global | `DL/DD/DF/DP/DT/DS/DG`, `ds` (per-voice send) | Runtime | Yes | `delay_clear` | Shared by default; or allocated buses | Hybrid (shared room buses + optional private) | Feedback tails continue |
| **Reverb & Chorus Buses** | `reverb_bus`, `chorus_bus` (`synth.h:61-68`) | Single global bus each | Engine-global | `reverb`, `rsend`, `chorus`, `csend` | Runtime | Yes | `*_clear()` | Yes (global room FX) | Keep global (CPU/RAM) | Tails decay naturally |
| **Control Events & Responders** | `control_events[1024]`, `control_response[256]`, `control_dispatch_ctx` (`api.c:70-116`) | `ce` `int32`; `256` bindings | Engine-global | `ce`, `/ceb`, `/cex`, `/cer`, `/ce!` | Runtime (`ce`) & Dispatch pump (`/ceb`) | Yes | `/ce!` removes binding | Bus global; user IDs & bindings scoped | Yes (`ce` ID map + responder owner `(ctr, gen)`) | **Dangling callbacks execute in wrong ctx!** |
| **MIDI Routes & Bindings** | `midi_route[SKRED_MIDI_ROUTE_MAX]`, `midi_binding[...]` (`midi.c:47-56`) | `16` ch, route/binding slots | Engine-global | `/mi`, `/mo`, `/mv`, `/mp`, `/mb` | Exec (bind) & Dispatch (MIDI in) | Yes | `/mvd`, `/mbd`, `/mC`, `/mbC` | Ports global; routes target `(ctr, gen)` | Routes bind to `(ctr, gen)` | Stale MIDI routes play wrong/freed voices |
| **Recording & Scope IPC** | `recorder.c`, `scope-ipc.h`, `sv.record_track` | Tracks `0..4` (`RECORD_TRACK_MAX`) | Engine-global | `r`, `rt`, `rv`, `/rg`, `/rw`, `/sg`, `/sm` | Runtime (`r` routing) & Exec | Yes | Explicit start/stop | Yes (global bus, per-track mix) | Bind container to `track_id` | Track metadata/routing remains |
| **Mixer / Transport** | `volume_user`, `tempo_bpm_milli`, `master_tick` (`synth-state.h`, `seq.c`) | Global scalar | Engine-global | `V`, `M` | Exec & Runtime | Yes | Engine lifetime | Master clock & DAC ceiling shared | Per-ctr `gain_db`, `mute`, `rate_scale` | `M`/`V` in scripts hijack global room |
| **Queue Tags (`seq_q`)** | `seq_q` (`QUEUE_SIZE = 2048`, `seq.h:17`) | Arbitrary `int` tag | Engine-global | `R`, `RR`, `eR`, `eRR`, `R!`, `DQ`, `DO?` | Exec & Runtime | Yes | Fires or `R!` | Global queue | Tag events with `(ctr, gen)` | Pending deferred events fire on freed voices! |
| **Parser Data Array & String Slots** | `ands_data(ctx->parse)`, `ctx->string_slot[16]` (`skode.h:181`) | Active array; `0..15` slots | Session (`skode_t`) | `D`, `d*`, `s>`, `<s`, `fmt` | Immediate / Exec only | Yes | Session lifetime | No (already per-`skode_t`) | Already session-local | None |

---

## 4. Audit of ID-Bearing Commands & Dynamic Reference Paths

**Critical finding:** Compile-time relocation *alone* is **not sufficient** in `sk3 6.0.4`. While literal IDs in `[v0 n60 l1]` can be relocated at compile time, the codebase has **seven dynamic/deferred ID paths** where numeric IDs are resolved *after* compilation or outside `skode_compile_program`:

1. **Dynamic Voice IDs via `$N` (`SKODE_OP_VOICE` + `var_mask`)**:
   - `run_program()` (`src/skode-event.c:558-563`) sets `current_voice_var = variable + 1`; `skode_execute_event()` (`src/skode-event.c:455-464`) reads `global_var[variable]` at **audio-thread event execution time**.
2. **Dynamic IDs via `&N` / `$N` in Compiled Opcodes (`resolve_program_arg`)**:
   - Any opcode argument using `$N` (`var_mask`) or `&N` (`stream_mask`) — e.g. `w$0`, `F&1`, `z$2 1`, `aa 5 $3`, `ce $4`, `DL $0 ...` — is resolved at **runtime** (`src/skode-event.c:493-509`). Note that `SKODE_OP_VOICE` currently handles `$N` (`var_mask`) but not `&N` (`stream_mask`).
3. **Runtime Voice-to-Voice Links**:
   - `G` (`link_midi`), `H` (`link_velo`), `HS` (`link_sync`), `A` (`amp_mod_osc`), `C` (`cz_mod_osc`), `F` (`freq_mod_osc`), `XM` (`ring_osc`), `PW` (`pwm_mod_osc`), `jc` (`SKODE_OP_JUMP_TO_CUE` 2-arg).
   - *Bug found during audit:* `remap_dependencies()` (`src/polyphony.c:79-94`) remaps 7 link fields when cloning polyphony group instances, **but omits `pwm_mod_osc`** (copied raw at `src/polyphony.c:127`).
4. **String-Template & Loop Generators (`map!`, `fmt`, `X:`, `X>`, `e!`)**:
   - `map!` (`src/skode-words-data.c:844-903`) formats Skode strings dynamically and calls `skode_consume_macro(ctx, cmd)` at execution time.
   - `e!` in compiled programs (`src/skode-event.c:166-203`) inlines `_skode_extra[index]` at compile time, whereas immediate `e!` compiles/runs at execution time (`src/skode-words-data.c:938-970`).
5. **Async Control-Event Responders (`/ceb`, `/cex`)**:
   - `skred_control_dispatch_pump()` (`src/api.c:673-695`) executes bound command strings against a **single global `control_dispatch_ctx`**, overwriting `.voice`, `.pattern`, `.step` from the event. It has no owning container or vocabulary binding.
6. **MIDI Bindings (`/mb`, `/mv`, `/mp`)**:
   - `skred_midi_route_event()` (`src/midi.c:528-575`) routes directly to physical `voice` or `pool`, and `/mb` expands `{ch}/{d1}/{d2}` into `skred_control_midi_command` (`src/api.c:208`) using the global `w` `skode_t`.
7. **Sequencer Runtime Jumps & Loops**:
   - `-j$N` / `-j&N`, `-s$N` / `-s&N` (`src/seq.c:476-515`), `-<target_p>` (`src/seq.c:516-529`), and `SKODE_OP_PATTERN_LOOP` (`src/skode-opcode-exec.c:290-305`) read pattern IDs or `global_var[]` at **sequencer tick time**.

---

## 5. Critique of the `v5.2.0` Container Brainstorm

### What Remains Valid
- Decoupling `sk_container_t` from `skode_t` (`ctx->container_id`) so one REPL/host can switch between mounted containers (`ctr -1` for legacy/global).
- Keeping `M` (master clock) and `V` (DAC ceiling) engine-global while giving containers `rate_scale`, `gain_db`, and `muted`.
- Per-container `skode_vocab_t` (inheriting global root) to isolate named macros.
- Explicit lifecycle (`ctr!` / `ctr_free`) with no automatic runtime GC.
- Binding `/ceb` responders and MIDI routes to the owning container.

### Where the `v5.2.0` Brainstorm Falls Short
1. **Contiguous `base + limit` slices cause severe waste & fragmentation:**
   - A drum kit needs 24+ wave slots (`w100+`), 8 voices, 4 patterns, and 0 poly pools. A synth rack needs 16 voices, 2 poly pools, 1 wave slot, and 16 patterns. Giving every container uniform `base/limit` slices either wastes scarce slots (`VOICE_MAX=256`, `global_stream=128`, `SKRED_POLY_POOL_MAX=16`, `auto_registry=256`) or fragments contiguous space after a few load/unload cycles.
   - **Verdict:** Contiguous `VOICE_ALIGN`-aligned blocks make sense *only* if polyphony groups/SIMD locality need contiguous voices (or even voices can use a small bitmap + contiguous-run allocator for `/pp`). Patterns, scenes, user waves, streams, automation defs, `e>` macros, `ce` IDs, and poly pools should use **non-contiguous bitmap/pool allocation + per-container virtual-to-physical ID lookup tables**.
2. **Compile-time relocation alone breaks `$N` / `&N` / `pattern_loop` / `/ceb`:**
   - The brainstorm treats compile-time relocation as sufficient for Phase 1 and defers page tables to Phase 2. As Section 4 proves, `v$0`, `w&1`, `-j$0`, and `pattern_loop` resolve IDs at runtime. A small, bounded per-container ID map (or tagging dynamic opcodes with `container_id` so runtime lookup is `O(1)` array indexing) is required from day one for correctness.
3. **Missing transactional loading & generation counters:**
   - The brainstorm has no staging/rollback mechanism if a script exhausts capacity halfway through `/ls`, and no `generation` counter to invalidate stale queue events (`seq_q`), responders, MIDI routes, or UI handles after `ctr_free`.
4. **Global `seq_edit_mutex` and `skred-web` structured API were unaddressed:**
   - High-frequency UI inspection and live pattern edits require lock-free snapshots and atomic draft-swap rather than ASCII scraping.

---

## 6. Recommended Container Architecture (4-Layer Model)

```
┌──────────────────────────────────────────────────────────────────────┐
│ Layer 1: Engine-Global (skred_engine_t + global transport/buses)     │
│  - Master clock (M, master_tick), sample_rate, output limiter, V     │
│  - Shared ROM/utility waves (w0..w99), reverb_bus, chorus_bus        │
│  - Global delay_bus[1..4] (shared room) + optional private buses     │
│  - Physical resource pools + owner/generation tables                 │
└───────────────┬──────────────────────────────────┬───────────────────┘
                │ owns physical slots              │ coordinates
┌───────────────▼──────────────────┐  ┌────────────▼───────────────────┐
│ Layer 2: Container (sk_container)│  │ Song / Meta-Conductor Layer    │
│  - id, generation, state, name   │  │  - Global Song steps/cues      │
│  - Virtual->Physical ID maps     │  │  - Quantized multi-container   │
│  - Local skode_vocab_t           │  │    Sequence/Scene transitions  │
│  - Local ESQ-1 Sequence runtime  │  └────────────────────────────────┘
│  - Local global_var[128] bank    │
│  - gain_db, mute, rate_scale     │
└───────────────▲──────────────────┘
                │ selected by (id, gen)
┌───────────────┴──────────────────┐  ┌────────────────────────────────┐
│ Layer 3: Session (skode_t)       │  │ Layer 4: External I/O          │
│  - container_id, container_gen   │  │  - MIDI ports -> (ctr, gen)    │
│  - voice/pattern/step cursors    │  │  - Audio input bus             │
│  - parser, data array, strings   │  │  - Recorder & Scope IPC tracks │
└──────────────────────────────────┘  └────────────────────────────────┘
```

### Multi-Session Concurrency Rule
Multiple `skode_t` sessions (e.g., REPL + HTTP/UDP + UI click handler) **may** target the same container concurrently on the control side, serialized by a lightweight control-plane container/edit lock (`ctx` state remains per-session; container state is protected by transactional edit-and-publish). Audio-thread execution never acquires any control lock.

---

## 7. Identifier Virtualization Strategy

| Strategy | Audio-Thread Cost | Dynamic `$N`/`&N` | Fragmentation | Unload Safety | Verdict |
|---|---|---|---|---|---|
| **A. Pure Contiguous Base/Limit** | 0 cycles (compile-time) | Fails unless runtime checks `base+v` | High (waves/patterns/pools) | Needs owner sweep | Insufficient alone |
| **B. Pure Runtime Page Table** | 1 array lookup per op | Works natively | Zero (pool-backed) | Instant | Slightly more RT work |
| **C. Hybrid (Recommended)** | **0 cycles for literals; `O(1)` lookup for `$N`/`&N`** | **Works natively** | **Zero (pool + bitmap)** | **Deterministic + generation** | **Best fit for `sk3`** |

**How Hybrid Relocation Works:**
1. **Compile/Parse Time (Literals):** When `ctx->container_id >= 0`, literal IDs (`v0`, `y2`, `w100`, `/SS 1`, `auto! 1`, `scene_define 0`, `e> 0`, `/pp 0`) are resolved through `c->v_map[]`, `c->p_map[]`, `c->w_map[]`, etc. (allocating on demand up to container/engine capacity, or failing cleanly). Compiled `event_program_t` stores **physical IDs**.
2. **Runtime (`$N` / `&N` / dynamic ops):** Opcodes in `event_program_t` carry `(container_id, container_gen)` on the program/event (or `sk_xlat_rt(ctr, gen, kind, virt_id)`). If `var_mask` / `stream_mask` is set, runtime resolution translates `virt_id -> phys_id` via `containers[ctr].*_map[virt_id]` in `O(1)` — and aborts safely if `containers[ctr].generation != gen`.
3. **ROM/Utility Wavetables (`w0..w99`):** Always unmapped (global read-only access). User/generated waves (`w >= 100`) map through `c->w_map[]`.
4. **Legacy Mode (`container_id == -1`):** 100% identity mapping (`virt == phys`), preserving all existing `.sk` scripts, opcodes, and macros unchanged.

---

## 8. Container Lifecycle, Transactional Loading & Safe Unloading

1. **States:** `CTR_FREE` → `CTR_ALLOCATED` → `CTR_LOADING` → `CTR_ACTIVE` → `CTR_STOPPING` → `CTR_UNLOADING` → `CTR_FREE`.
2. **Transactional Loading:**
   - Before executing a container package/script, `ctr_begin_load(id)` snapshots or marks newly claimed physical slots as `PROVISIONAL`.
   - If any step fails (syntax error, capacity exhausted, missing asset), `ctr_rollback(id)` frees only the `PROVISIONAL` claims and restores prior state—zero leaked voices, patterns, or waves.
   - `ctr_commit(id)` atomically increments the container's `generation` and transitions it to `CTR_ACTIVE`.
3. **Deterministic Unload (`ctr_free id`) Order:**
   1. Transition container state to `CTR_UNLOADING` and **bump `generation`** immediately (invalidates all pending queued `seq_q` events, `/ceb` responders, MIDI routes, and UI handles in `O(1)`).
   2. Stop all container-owned patterns (`SEQ_STOPPED`) and clear container scene state.
   3. Release/halt all polyphony pools owned by the container.
   4. Gate off, clear automation lanes (`sk3_env_reset_voice`), clear voice links, and silence all container-owned physical voices.
   5. Purge matching `(container_id, old_gen)` entries from `seq_q`, `control_response[]`, `midi_route[]`, and `midi_binding[]`.
   6. Free user wave buffers (`sw.data[phys_w]` where refcount hits 0), reset `c->vocab` (`skode_dict_vocab_destroy`), and return all physical slots to the engine's free bitmaps.

---

## 9. Sequencing, Clock, ESQ-1 Alignment & Song Layer

### 9.1 Mapping `sk3` to the Ensoniq ESQ-1 Mental Model
| ESQ-1 Concept | `sk3` Container Equivalent | Ownership & Behavior |
|---|---|---|
| **Track** | Pattern (`y<n>`) + Voice(s) | Individual instrument/lane event stream (`steps[]`, `modulo`, `rate`, `mute`). |
| **Sequence** | Container Scene (`scene_id`, 8 lanes) | Coordinated group of up to 8 Tracks/Patterns running together inside **one** container (`c->active_scene`, `c->pending_scene`, `c->lane_pattern[8]`, `c->scene_loop_counter`). |
| **Song** | **Global Conductor / Song Layer** | First-class ordered/queued arrangement across **multiple containers**: each Song Step specifies per-container Sequence/Scene cues + repeat/loop count + next Song Step. |

**Why Song must be designed in Phase A:** Without a first-class Song layer above containers, multi-container performances fall back to ad-hoc `y0` conductor hacks (`demos/kontrol_808.sk`). Designing `sk_song_step_t` in Phase A guarantees clean separation: containers own **Tracks** and **Sequences (Scenes)**; the global conductor owns the **Song**.

### 9.2 Clock & Rate Semantics
- Master BPM (`M`) and `master_tick` remain engine-global so all containers stay phase-locked.
- Each container has `rate_scale` (default `1.0`, e.g., `0.5` half-time, `2.0` double-time). Inside a container, `M` in a loaded `.sk` file is advisory/ignored (or optionally sets `rate_scale` relative to global BPM if requested), never hijacking the room clock.
- Container-local `yp` (master pattern) defaults to that container's pattern `0` (for downbeat sync within that container), while Song transitions quantize to a global bar/beat reference.

---

## 10. Asynchronous Control Events & Responder Lifetime Safety

- **Problem Today:** `/ceb` and `/cex` store raw command strings and run on global `control_dispatch_ctx` (`src/api.c:88-116`).
- **Fix:**
  - `skred_control_response_binding_t` stores `{ int container_id; uint32_t container_gen; skode_vocab_t *vocab; ... }`.
  - When `skred_control_dispatch_pump()` fires a binding:
    1. If `container_id >= 0`, check `containers[container_id].state == CTR_ACTIVE && containers[container_id].generation == container_gen`. If mismatched, **drop and auto-remove the stale binding**.
    2. Set `dispatch_ctx.container_id = binding.container_id`, `dispatch_ctx.container_gen = binding.container_gen`, and `dispatch_ctx.vocab = binding.vocab` before executing `skode_consume()`.
  - `ce <id>` translates user event IDs (`ce_map`) per container so two modules using `ce 99` never trigger each other's responders.

---

## 11. Mixer, Effects & Shared Engine Resources

- **Master `V` & Limiter:** Remain engine-global (final DAC headroom).
- **Per-Container Gain & Mute:** `c->gain_db` and `c->muted` are applied when summing container voices into the mix/track buses (`synth.c`). Inside a container, `V` maps to `c->gain_db` (or is clamped/advisory) rather than changing global output volume.
- **Effects:**
  - **Reverb & Chorus:** Stay global shared room buses (`reverb_bus`, `chorus_bus`) to keep CPU/RAM bounded.
  - **Delay Buses (`1..4`):** Hybrid model — by default, voices send (`ds`) to shared global delay buses; optionally a container can claim a private delay bus if dedicated `DL`/`DS` settings are required.
  - **Mute/Unload on Shared FX:** Muting or unloading a container zeroes its dry output and its `ds`/`rsend`/`csend` *inputs* to shared FX buses so existing FX tails decay naturally without cutting off other containers' reverb/delay tails.

---

## 12. Real-Time Safety & Lock-Free Pattern Publication

1. **Decouple `seq_edit_mutex` from the audio thread:**
   - Replace in-place mutation of `seq_storage[p].steps[]` under `seq_edit_mutex` with **immutable compiled step/pattern snapshots** (double-buffered or atomic pointer swap per pattern).
   - Control thread builds/compiles a new `seq_pattern_snapshot_t` off-thread, validates it, and publishes it via an atomic pointer store + generation bump.
   - Audio thread reads the active snapshot pointer **lock-free** (`atomic_load_ptr`), never skipping a tick (`do_pattern` never fails a trylock).
   - Old snapshots are retired to a bounded epoch/retirement list and freed on the control thread once the audio callback advances its `audio_epoch` past the swap.
2. **Fix `SKODE_OP_AUTO_ATTACH` (`src/skode-opcode-exec.c:708-717`):**
   - Ensure `auto_instance_create()` uses a fixed pre-allocated pool (never `malloc`/`free`) when invoked from audio-thread compiled programs.

---

## 13. Embedding API & First-Class Structured UI Support (`skred-web`)

The embedding API (`src/api.h`) must not force hosts like `skred-web` to parse ASCII or mutate REPL cursor state:

1. **Opaque Container Handles:** `typedef struct { int16_t id; uint32_t gen; } sk_container_handle_t;`
2. **Inspect (Lock-Free Snapshots):**
   - `skred_container_snapshot(handle, sk_container_info_t *out)` — returns state, generation, name, `gain_db`, `muted`, `active_scene`, `pending_scene`, `lane_pattern[8]`, `scene_loop_counter`, resource counts, and dirty/change generation counters without acquiring any mutex.
   - `skred_container_pattern_snapshot(handle, int virt_pat, sk_pattern_info_t *out)` — returns `running`, `queued`, `muted`, `step`, `length`, `modulo`, `title`, and `edit_gen`.
3. **Click / Start / Stop / Cue (Idempotent, Context-Free):**
   - `skred_container_cue_scene(handle, int virt_scene, sk_quant_t quant)` (immediate, step, bar, end-of-scene)
   - `skred_container_cue_pattern(handle, int virt_pat, int action, sk_quant_t quant)` (`start` / `stop` / `cancel`)
   - `skred_container_set_gain(handle, float db)` / `skred_container_set_mute(handle, int muted)`
   - None of these touch `skode_t` (`ctx->voice`, `ctx->pattern`, `ctx->container_id`).
4. **Edit / Apply (Transactional Draft-Validate-Swap):**
   - `skred_pattern_edit_begin(handle, int virt_pat)` → edit steps/length/modulo in draft → `skred_pattern_edit_commit()` (validates & atomically swaps snapshot) or `skred_pattern_edit_abort()` (leaves running state untouched).
5. **Change Notification:**
   - Per-container `state_gen` atomic counter + existing ring-buffer control events tagged with `(container_id, container_gen)` so UIs immediately detect REPL-driven changes.

---

## 14. `.sk` Container Format, Musical Content & Backward Compatibility

- **Backward Compatibility (`container_id = -1`):**
  - Default `skode_t` starts with `container_id = -1` (raw global mode). All existing `.sk` scripts, macros, opcode numbers (`enum` in `src/skode.h`), and public `skred_*` APIs continue working identically.
- **Container Package Model:**
  - Fits existing `.sk` and `.zip` (`VFS` / `miniz`) support: a `.sk` file or `.zip` bundle with an optional header/manifest declaring requested resource budgets (voices, patterns, waves, streams, poly pools) + `main.sk` + `.wav` assets, validated before commit.
- **Why NOT stop at a pure `.sk` Slot-Contract?**
  - A `.sk` Slot-Contract (`kits/` = `v0..7`, `synths/` = `v8..15`) is useful only as a quick musical workflow test, **not** as an architecture: physical IDs still collide, scenes remain global, and unloading/reclaiming resources is impossible.

---

## 15. Prioritized Risks & Unresolved Decisions

| Priority | Risk / Open Question | Impact | Mitigation |
|---|---|---|---|
| **P0 (High)** | `seq_edit_mutex` trylock causes dropped sequencer ticks under UI/live-edit load | Timing jitter across all containers | Replace with atomic snapshot publication + audio epoch retirement (Phase B/pre-B) |
| **P0 (High)** | Dynamic `$N`/`&N` IDs & `pwm_mod_osc` missing from `remap_dependencies()` | Cross-container corruption or silent polyphony bug | Fix `pwm_mod_osc` remap; tag dynamic ops with `(ctr, gen)` for `O(1)` runtime translation |
| **P1 (Med)** | `VOICE_MAX_HARD_LIMIT` (256) and `SKRED_POLY_POOL_MAX` (16) exhaustion with 4+ racks | Container load fails on large sets | Support configurable `poly_pool` cap and clear capacity error reporting + rollback |
| **P1 (Med)** | Delay bus sharing vs isolation (`DELAY_BUS_COUNT = 4`) | Two modules overwrite `DL`/`DS` tap times | Keep 1–4 shared by default; allow optional private bus claim in Phase C |
| **P2 (Low)** | `rate_scale` fractional step alignment across containers | Polymetric drift if non-power-of-two | Derive per-container phase/tick from global `master_tick * rate_scale` using fixed/rational accumulator |
