# SK3 Automation Runtime Architecture & Design (v4.0.0)

## 1. System Overview

The SK3 Automation Engine provides a dedicated, deterministic, sample-accurate timeline execution runtime for dynamic parameter modulation, envelope generation, and sequenced trajectories.

### Architectural Separation
- **Binary Opcode Protocol (BOP):** Serves as the sparse, high-throughput command interface (40-byte cache-aligned messages) for lifecycle management, note events, and parameter handoff. BOP does *not* execute per-sample interpolation or micro-timelines.
- **Automation Runtime:** A dedicated bounded timeline executor running sample-by-sample inside the audio render loop (`synth_capture`).

```
Control Thread / Network / Script
   │
   ├─► [ands / repl] ──► auto_compile_dsl() ──► auto_def_seal() ──► auto_registry
   │
   ├─► [BOP Events]  ──► skred_dispatch_opcode()
   │                         │
   └─► [Live Params] ──► auto_instance_schedule_param() (Lock-free SPSC Ring Buffer)
                             │
─────────────────────────────┼─────────────────────────────────────────────
Audio Thread (`synth_capture`)│
                             ▼
                auto_runtime_process_updates(current_sample)
                             │
          ┌──────────────────┴──────────────────┐
          │  auto_runtime_step_sample()         │
          │  ┌───────────────────────────────┐  │
          │  │ Voice N (Active Lanes 0..3)   │  │
          │  │ - Ramp Interpolation (Sample) │  │
          │  │ - Sequential Instruction Step │  │
          │  └───────────────┬───────────────┘  │
          └──────────────────┼──────────────────┘
                             ▼
                     synth_op_execute()
              (Pitch, Amp, Filter, PWM, etc.)
```

---

## 2. Zero-Allocation & Real-Time Guarantees

In accordance with strict audio engine design principles:
1. **Zero Dynamic Allocation:** No calls to `malloc`, `free`, `realloc`, or container expansion in the audio render path. All resources (`auto_def_t`, `auto_instance_t`, `auto_lane_t`, parameter queues) are statically pre-allocated at initialization.
2. **Lock-Free Concurrency:** Parameter updates from the control thread to the audio thread utilize a single-producer single-consumer (SPSC) circular queue (`s_update_queue`) with acquire-release memory barriers, and 32-bit atomic load/store (`atomic_load_float`, `atomic_store_float`).
3. **No String Operations in Audio Thread:** Parsing and dictionary lookup occur strictly during definition creation (`auto_compile_dsl`) or dispatch setup off the audio thread.
4. **Bounded Execution:** Instructions advance strictly by time epoch (`next_sample`). There are no unbounded catch-up loops.

---

## 3. Multi-Lane Per-Voice Architecture

Each synthesizer voice supports up to **4 concurrent, independent automation lanes** (`AUTO_LANES_PER_VOICE = 4`).

### Lane Independence
Each lane maintains independent state:
- Program Counter (`pc`)
- Target Sample Epoch (`next_sample`)
- Active continuous ramp interpolation (`active_ramp`)
- Loop iteration counters
- Lifecycle State (`FREE`, `STOPPED`, `RUNNING`, `PAUSED`, `COMPLETED`)

### Destination Bitmask Ownership & Conflict Policy (Option A)
Each automation definition declares a `dest_mask` representing the union of all destinations it writes to.
Voices track `owned_dest_mask` across all active lanes.

- **Option A Conflict Policy:** When attempting to attach an instance to a lane via `auto_lane_attach()`, if the instance's `dest_mask` overlaps with destinations already owned by another lane on that voice, the attach operation is **strictly rejected** with `AUTO_ERR_DEST_CONFLICT`.
- **Lane Detach:** Calling `auto_lane_detach(voice, lane)` explicitly frees the lane and clears its destinations from `owned_dest_mask`, allowing another automation definition targeting those destinations to be attached.

---

## 4. Voice Stealing & Generation Protection

To prevent stale automation writes from corrupting newly allocated notes:
- Each voice has a generation counter `s_voice_generation[voice]`.
- Whenever a voice is stolen or reset (`voice_reset()` -> `auto_voice_reset()`), `s_voice_generation[voice]` is incremented and active lanes are detached.
- Inside `auto_runtime_step_sample()`, each lane checks its snapshot `lane->voice_gen == s_voice_generation[voice]`. If a mismatch is detected, the lane detaches immediately without applying writes.

---

## 5. Sample-Accurate Timing & Curves

Timing references the global atomic sample counter `SAMPLE_COUNT_GET()` (`synth_sample_count`).
- **SET:** Fires instantaneously at `sample_epoch`.
- **RAMP:** Interpolates values per-sample from `start_val` to `target_val` over `duration_samples`.
  - **Linear:** `f(t) = start + t * (target - start)`
  - **Quadratic:** `f(t) = start + t^2 * (target - start)`
  - **Exponential:** `f(t) = start + t^3 * (target - start)`
- **WAIT:** Advances `next_sample` by `duration_samples`.

---

## 6. Future Envelope & Modulation Unification Assessment

While SK3 4.0.0 preserves specialized DSP features (`HS` hard-sync, `l` trigger delay, analog filter saturation) in their dedicated implementations, the shared operations layer (`synth-ops.h`) and automation runtime provide the foundation for future migration:
- Existing envelopes (ADSR) can be transparently compiled into sealed 4-instruction automation definitions.
- LFO modulators can map to looping 2-ramp automation instances.
- A future unified modulation matrix can route automation lanes directly to arbitrary voice parameters without duplicating envelope/LFO code.
