# Opcodes and Schema-Driven Generation

Rather than hand-maintaining struct layouts, opcode dispatch jump tables, and foreign-function bindings across multiple targets (C, WASM, Gleam), `sk3` uses a **declarative schema compilation pipeline**.

---

## 1. Schema Pipeline Architecture

```
[ schema/synth/*.def ]      ──[ tools/mksynth ]──>  src/gen/synth_state_gen.h
                                                    src/gen/synth_alloc_gen.c
                                                    src/gen/synth_voice_ops_gen.c
                                                    src/gen/test_schema_bounds_gen.c

[ schema/opcodes/**/*.def ] ──[ tools/mkopcodes ]─> src/gen/skode_dict_gen.h
                                                    src/gen/skred_opcodes_gen.c
                                                    src/gen/skode-doc.inc
                                                    reference/REFERENCE.md
```

### Key Benefits
- **Zero Runtime Overhead**: Opcode handlers and state offsets compile directly to native C struct offsets and switch/jump tables.
- **Automated Boundary Verification**: `mksynth` generates a standalone test binary (`test_schema_bounds`) that validates bitmasks, field sizes, and struct alignment at compile time.
- **Document Synchronization**: The complete 13,000+ line reference manual ([reference/REFERENCE.md](../reference/REFERENCE.md)) is generated automatically from the opcode definitions, preventing documentation drift.

---

## 2. Synthesizer State Schemas (`schema/synth/`)

Synthesizer schemas specify memory structures, voice allocations, and bounds.

Example voice field definition in `schema/synth/voice.def`:

```text
field nm {
    type: float
    default: 0.0
    min: 0.0
    max: 1.0
    doc: "Intra-voice noise mix ratio (0.0 to 1.0)"
}
```

Running `make gen` produces:
1. Struct-of-arrays definitions in `src/gen/synth_state_gen.h`.
2. Safe initialization and reset code in `src/gen/synth_alloc_gen.c`.
3. Boundary assertion tests in `src/gen/test_schema_bounds_gen.c`.

---

## 3. Opcode Dictionary Schemas (`schema/opcodes/`)

Opcode definitions reside under categorized directories:
- `schema/opcodes/voice/`: Voice manipulation (`f`, `n`, `a`, `w`, `k`, `q`, etc.)
- `schema/opcodes/seq/`: Pattern and event sequencing
- `schema/opcodes/wave/`: Wavetable rendering and sample loading
- `schema/opcodes/sys/`: Diagnostics, dictionary search, and system commands

Example opcode definition for `nm` (`schema/opcodes/voice/nm.def`):

```text
word nm {
    doc: "Sets intra-voice noise mix ratio (0.0=off, 1.0=pure noise)"
    category: voice
    clause (float ratio) {
        opcode: OP_VOICE_NOISE_MIX
        execution: realtime
        doc: "Applies noise mix ratio to current voice"
    }
}
```

Running `tools/mkopcodes`:
1. Generates the numeric opcode constant `SKODE_OP_VOICE_NOISE_MIX`.
2. Emits the Forth dictionary lookup trie in `src/gen/skode_dict_gen.h` (including any comma-separated `@alias` entries, which share the same clause table with zero code duplication).
3. Adds the handler dispatch case in `src/gen/skred_opcodes_gen.c` (complex bodies call `skode_exec_*` helpers in `src/skode-words-{dsp,seq,data,system}.c`; there is no separate hand-maintained registration table).
4. Updates [reference/REFERENCE.md](../reference/REFERENCE.md).

### Naming & Alias Conventions (6.1+)
- Classic short 1–2 letter commands (`v`, `n`, `a`, `f`, `y`, `x`, `z`, `M`) remain first-class for fast live-coding.
- Readable compound aliases use `/` as an unshifted separator (`ctr/load`, `ctr/gain`, `scene/now`, `song/step`, `pat/step`, `pat/len`, `pat/run`) and are declared via `@alias` directly in the word's `.def` file.
- Users can also define container-scoped aliases at runtime with `[target] [new] alias` (or `[new target] alias`).

---

## 4. Render Pipeline Schema (`schema/pipeline/`)

`schema/pipeline/synth_pipeline.def` describes the DSP stages executed inside `synth_capture()`, and `tools/mkpipeline` compiles it to `src/gen/synth_pipeline_gen.inc` (and Mermaid/Pikchr/DOT diagrams via `make topology*`).

- **Validated at build time:** stage presence, duplicate stage IDs, and `@depends` existence/acyclicity (`@produces` also labels Mermaid edges).
- **Informational metadata:** `@reads`, `@writes`, `@consumes`, `@source`, and `@early_exit` are parsed as documentation metadata and are **not** cross-checked against C struct fields or control-flow paths by `tools/mkpipeline`.

---

## 5. Running Schema Checks

To verify that generated code matches the current schemas without modifying working files:

```bash
make test-schema
```

If a field is out of range or misaligned, the test immediately fails with a descriptive error before any audio code compiles.
