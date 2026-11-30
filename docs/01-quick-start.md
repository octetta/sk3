# Quick Start Guide

This guide walks you through building `sk3`, launching the audio engine, and interacting with it via the CLI REPL, TCP, and demo files.

---

## 1. Prerequisites

A standard C99 compiler toolchain is required:
- **C Compiler**: `gcc` or `clang`
- **Build System**: `make` and `cmake` (>= 3.20)
- **Audio Backend**: ALSA (Linux) or CoreAudio (macOS)
- **Optional (WASM)**: Emscripten SDK (`emcc`)

---

## 2. Building the Native Engine

Clone the repository and run:

```bash
# 1. Compile schema-driven opcode tables and synth state headers
make gen

# 2. Run boundary invariance tests on generated C structures
make test-schema

# 3. Build the native library and CLI binary
make native
```

The compiled binaries and libraries are located in `build/`:
- `build/sk3` (CLI binary, with symlink `build/skred`)
- `build/libapi.a` (Static C library)
- `build/libapi.so` / `libapi.dylib` (Shared C library)

---

## 3. Running the Engine & Interactive REPL

Start the engine with default audio settings (44.1 kHz, 16 voices):

```bash
./build/sk3
```

This launches the interactive Skode REPL. You can type commands directly:

```forth
# Play a 440 Hz sine wave on voice 0 at 0 dB, trigger now
v0 w0 f440 a0 l1

# Change to saw wave, sweep filter cutoff down, add resonance
v0 w2 k800 q4.0

# Silence voice 0
v0 a-100 l0
```

---

## 4. Connecting Over TCP / Network

By default, `sk3` starts a polymorphic server on port `60440`. You can stream commands from any terminal or script:

### Raw TCP (Netcat / Socat)
```bash
echo "v0 w1 n60 a0 k1200 q2.0 l1" | nc localhost 60440
```

### HTTP REST
```bash
curl -X POST http://localhost:60440/command -d "v0 w2 n64 a0 l1"
```

---

## 5. Playing Scripts and Demos

Run any `.sk` Skode script file:

```bash
./build/sk3 samples/demo.sk
```

For tracker module playback and conversion demonstrations, see [demos/mod-to-skode.md](file:///home/stewartj/book/sk3/demos/mod-to-skode.md).
