# Architecture and Invariants

`sk3` is a constraint-driven C99 polyphonic synthesizer and audio engine controlled by an embedded Forth-inspired domain-specific language called **Skode**.

---

## 1. Core Engineering Invariants

The engine adheres to strict systems-programming constraints:

1. **Zero Dynamic Allocation on the Audio Thread**: No calls to `malloc`, `free`, `realloc`, or OS synchronization primitives (e.g. mutexes, condition variables) are permitted within the audio callback path. All state structures, delay lines, event queues, and automation lanes are sized and allocated at startup.
2. **Deterministic Sample-Accurate Timing**: Scheduled events and automation parameter ramps execute with discrete sample precision on the audio thread clock.
3. **Sparse Voice Rendering**: Inactive voices (amplitude at silence or envelope terminated) consume zero DSP rendering cycles. The voice loop skips inactive voices after checking the voice allocation bitmask.
4. **Numeric Opcode Dispatch**: In performance-critical and network paths, text tokens are converted to 16-bit numeric opcodes dispatched via jump tables, bypassing string matching.
5. **Code-Generated Contract Invariance**: Voice state layouts, struct offsets, and opcode dispatch tables are generated directly from declarative `.def` schemas, guaranteeing ABI synchronization across native C, WebAssembly, and Gleam.

---

## 2. Threading & Concurrency Model

`sk3` separates control-plane execution from the real-time audio thread:

```
[ Control Thread / Network Thread / CLI REPL ]
                       │
             skode_eval() / BOP Parser
                       │
              Lock-Free Event Queue
                 (skqueue_t)
                       │
                       ▼
             [ Real-Time Audio Thread ]
     audio_callback() -> synth_render_frames()
                       │
       ┌───────────────┼───────────────┐
       ▼               ▼               ▼
   Voice Loop      Delay Bus    Automation Lanes
 (Sparse Eval)    (Biquad FX)   (Sample-Accurate)
```

- **Audio Render Thread**: Driven by the audio backend (ALSA, CoreAudio, or WebAudio worklet). Runs `audio_callback()`, pops commands from the lock-free queue (`skqueue_t`), executes pending realtime opcodes, updates automation lanes, and renders interleaved stereo frames.
- **Control / REPL Thread**: Parses Skode script text or command strings, handles Forth dictionary expansion and macro evaluation, and pushes compiled realtime events to the queue.
- **Network Thread**: Single-threaded non-blocking `select()` server that sniffs incoming TCP connections on port 60440 and converts incoming lines or binary frames into commands.

---

## 3. Synthesizer State & Memory Layout

Voice parameters in `synth_t` use a **Struct-of-Arrays (SoA)** memory layout:
- `float f[MAX_VOICES]`: Current oscillator frequency.
- `float a[MAX_VOICES]`: Amplitude level.
- `uint8_t w[MAX_VOICES]`: Active waveform mode (0 = Sine, 1 = Pulse/PWM, 2 = Saw, etc.).
- `float k[MAX_VOICES]`: Filter cutoff frequency.
- `float q[MAX_VOICES]`: Filter resonance.
- `float nm[MAX_VOICES]`: Intra-voice noise mix ratio (0.0 to 1.0).
- `uint8_t ns[MAX_VOICES]`: Intra-voice noise source mode (Game Boy LFSR, pink, white).

This layout maximizes CPU register locality and cache efficiency when batch-processing voices during DSP inner loops.

---

## 4. Code Generation Pipeline

The build system relies on declarative schema definitions under `schema/`:

```
schema/synth/*.def   ──[ tools/mksynth ]──> src/gen/synth_state_gen.h
                                            src/gen/synth_alloc_gen.c
                                            src/gen/test_schema_bounds_gen.c

schema/opcodes/**/*.def ─[ tools/mkopcodes ]─> src/gen/skode_dict_gen.h
                                               src/gen/skred_opcodes_gen.c
                                               reference/REFERENCE.md
```

- **`mksynth`**: Compiles voice and engine fields into C struct layouts, allocation routines, and compile-time boundary invariance checks.
- **`mkopcodes`**: Scans opcode clause definitions, assigns numeric opcode IDs, constructs the static Forth search dictionary, and generates reference documentation.

---

## 5. What is Solid vs. What is Still Evolving

### Solid & Production-Tested
- Core additive, wavetable, and PolyBLEP oscillator generation (`w0`–`w4`).
- Intra-voice noise generator (`nm`, `ns`, `NT`) with NES and Game Boy LFSR emulation.
- State-variable resonant filter with analog saturation drive (`k`, `q`, `m`, `jd`).
- Universal Automation Lanes (`auto!`, `aa`, `as`, `ap`, `ad`, `av`) with destination collision protection.
- Schema compiler pipeline (`mksynth`, `mkopcodes`) and automated invariance test harness.
- Polymorphic TCP/HTTP/WebSocket listener and 40-byte Binary Opcode Protocol (BOP).

### Evolving / Secondary
- Physical modeling toolkit (`src/sk_dsp.h` waveguides and formant models): fully functional in DSP tests and standalone demos, but exposed primarily through raw sample rendering DSL.
- Ephemeral clipboard sharing (`/share`, `/load`): depends on external pastebin service availability.
- Voice-pool allocator (`polyphony.c`): functional for standard voice stealing; advanced multi-timbral dynamic split configurations continue to be refined.
