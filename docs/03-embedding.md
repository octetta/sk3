# Embedding and C API Integration

`sk3` exposes a minimalist, C99-compatible embedding interface declared in [`src/api.h`](file:///home/stewartj/book/sk3/src/api.h). The runtime library is built as both a static archive (`libapi.a`) and a shared library (`libapi.so` / `libapi.dylib`).

---

## 1. Core C API Lifecycle

### Starting and Stopping the Engine

```c
#include "api.h"

// Initialize the engine and start the audio output thread:
// - frames: Audio buffer size (e.g., 256 or 512 samples)
// - voices: Number of polyphonic voices to allocate (e.g., 16 or 32)
// - udp_port: UDP port for datagram events (-1 to disable)
int err = skred_start(256, 16, -1);
if (err != 0) {
    // Handle startup failure
}

// Send Skode commands to the engine:
skred_command("v0 w2 n60 a0 k1200 q2.0 l1");

// Gracefully stop audio and release all resources:
skred_stop();
```

---

## 2. Headless & Offline Frame Rendering

For non-realtime rendering, game engines, or custom audio backends, you can render audio frames manually without starting background threads:

```c
#include "api.h"

// Initialize headless engine state
skred_init(16);

// Send commands
skred_command("v0 w0 n69 a0 l1");

// Render 512 interleaved stereo float frames into buffer
float output_buffer[512 * 2];
skred_render(output_buffer, 512);

// Tear down
skred_cleanup();
```

---

## 3. High-Velocity Binary Control: BOP API

For high-rate parameter updates (such as tracker tick replay or game controller sweeps), bypass text parsing using the Binary Opcode Protocol (BOP):

```c
#include "api.h"

// Construct a 40-byte BOP message
skred_bop_msg_t msg;
msg.opcode = 100; // Opcode ID for frequency/pitch
msg.voice  = 0;   // Target voice 0
msg.argc   = 1;   // 1 argument
msg.flags  = SKRED_BOP_FLAG_FIXED;
msg.args[0] = 440.0f;

// Dispatch directly to the engine's event queue
skred_bop_dispatch(&msg);

// Or dispatch an array of batched messages atomically:
skred_bop_msg_t batch[16];
// ... fill batch ...
skred_bop_dispatch_batch(batch, 16);
```

---

## 4. CMake Integration

Add `sk3` to your `CMakeLists.txt`:

```cmake
add_subdirectory(path/to/sk3)
target_link_libraries(your_target PRIVATE skred_static)
target_include_directories(your_target PRIVATE path/to/sk3/src)
```

Link requirements:
- Linux: `pthread`, `m`, `dl`, `asound`
- macOS: `pthread`, `m`, `-framework CoreAudio`, `-framework AudioToolbox`

---

## 5. WebAssembly & AudioWorklet

To compile `sk3` for web browsers:

```bash
make wasm
```

This generates `build_wasm/skred_api.js` and `build_wasm/skred_api.wasm`. The WASM build exposes the identical C API to JavaScript and runs inside standard WebAudio AudioWorklet nodes without external dependencies.
