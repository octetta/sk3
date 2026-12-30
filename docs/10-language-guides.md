# Language & Host Integration Guides

This guide shows pragmatic, idiomatic ways to drive or embed `sk3` (`v7.4`) from **C**, **Browser JavaScript**, **BEAM languages (Erlang, Elixir, Gleam, LFE)**, and **Python**.

For full reference details, see [03. Embedding](03-embedding.md), [06. Control & Networking](06-control-and-networking.md), [09. SKB Binary Cartridges](09-skb-bundles.md), and the [Binary Opcode Protocol (BOP) Spec](../reference/bop.md).

---

## 1. C / Embedded Audio Programmers

`sk3` splits the engine into composable C99 libraries so you only link what your host needs:

| Target | What It Includes | Primary Header(s) | Best For |
| --- | --- | --- | --- |
| `libsk3_dsp.a` | Pure Layer 1 DSP kernel (oscillators, filters, envelopes, FX, voices) | [skred_dsp.h](../src/skred_dsp.h) | Custom synths, plugin backends, bespoke sequencers |
| `libsk3_clock.a` | Layer 1 DSP + Layer 2 sample clock, pattern/scene engine, `.skb` loader | [skred_clock.h](../src/skred_clock.h), [skred_bundle.h](../src/skred_bundle.h) | Standalone musical machines & `.skb` cartridge players |
| `libapi.a` / `libapi_shared.so` | Full engine + Skode VM + containers + MIDI/network/VFS | [api.h](../src/api.h) | Livecoding hosts, embedded studios, FFI |

### Real-Time Rules for C Hosts
- **Never allocate or lock on the audio thread**: `skred_dsp_render()` and `skred_clock_process_block()` are deterministic and allocation-free.
- **Keep setup on the control thread**: Wrap parameter/wave setup in `skred_dsp_begin_config()` / `skred_dsp_end_config()` or use `skred_dsp_exec_op()` for real-time voice ops.

### Example A: Pure Layer 1 DSP Kernel (`libsk3_dsp.a`)
```c
#include "skred_dsp.h"

int main(void) {
    skred_dsp_config_t cfg = {
        .sample_rate = 48000.0,
        .max_voices  = 16,
        .max_waves   = 32,
        .event_sink  = NULL,
    };
    skred_dsp_t *dsp = skred_dsp_create(&cfg);

    /* Configure voice 0 and trigger a 440 Hz note */
    skred_dsp_exec_op(dsp, 0, SYNTH_OP_WAVE, 1.0f);   /* Sawtooth */
    skred_dsp_exec_op(dsp, 0, SYNTH_OP_FREQ, 440.0f);
    skred_dsp_exec_op(dsp, 0, SYNTH_OP_AMP, -6.0f);
    skred_dsp_exec_op(dsp, 0, SYNTH_OP_TRIG, 1.0f);

    float out[256 * 2];
    skred_dsp_render(dsp, out, NULL, 256, 2, 0);

    skred_dsp_destroy(dsp);
    return 0;
}
```

### Example B: Musical Machine Playing a `.skb` Cartridge (`libsk3_clock.a`)
```c
#include "skred_dsp.h"
#include "skred_clock.h"
#include "skred_bundle.h"

/* Load a precompiled .skb file into Layer 1 + Layer 2 with zero Skode VM */
void run_cartridge(const uint8_t *skb_bytes, size_t skb_len) {
    skred_dsp_config_t cfg = { .sample_rate = 48000.0, .max_voices = 64, .max_waves = 128 };
    skred_dsp_t *dsp = skred_dsp_create(&cfg);
    skred_bundle_player_t *player = skred_bundle_player_create(dsp);

    skred_clock_callbacks_t cbs = {
        .user      = player,
        .exec_step = skred_bundle_exec_step,
    };
    skred_clock_t *clk = skred_clock_create(48000.0, &cbs);

    if (skred_bundle_load(player, skb_bytes, skb_len) == 0) {
        float out[128 * 2];
        skred_clock_process_block(clk, dsp, out, NULL, 128, 2, 0);
    }

    skred_clock_destroy(clk);
    skred_bundle_player_destroy(player);
    skred_dsp_destroy(dsp);
}
```

If you need full Skode evaluation, containers, or MIDI from C, link `libapi.a` and use `skred_init()`, `skred_command()`, and `skred_bundle_load_into_container()` from [api.h](../src/api.h).

---

## 2. Browser JavaScript & WebAudio

`sk3` builds two browser-ready AudioWorklet engines via `bash wasm/mkwasm` (zero `SharedArrayBuffer` requirement — works in standard HTTPS pages and iframes):

- **`skred_worklet_engine.wasm`** (via [skred_worklet_processor.js](../wasm/skred_worklet_processor.js)): Full Skode + DSP + sequencer engine for live-coding `.sk` scripts.
- **`skred_player.wasm`** (see [player-card.html](../wasm/player-card.html)): Lightweight `.skb` cartridge player without the Skode parser/compiler front end.

### Driving the `skred_worklet_engine` AudioWorklet from the Browser Main Thread
```js
const ctx = new AudioContext({ sampleRate: 48000 });
await ctx.audioWorklet.addModule("wasm/skred_worklet_processor.js");

const sk3Node = new AudioWorkletNode(ctx, "skred-worklet-processor", {
  numberOfInputs: 0,
  numberOfOutputs: 1,
  outputChannelCount: [2],
});
sk3Node.connect(ctx.destination);

// Initialize the WASM engine inside the worklet
sk3Node.port.postMessage({ type: "init", sampleRate: ctx.sampleRate });

// Send Skode commands or scripts once ready
sk3Node.port.postMessage({ type: "cmd", text: "v0 w1 f220 a-6 t" });
sk3Node.port.postMessage({ type: "script", text: "M 128 16\np0 [0] [t]\n0 +y" });

// Inject raw MIDI bytes (e.g. from WebMIDI API)
sk3Node.port.postMessage({ type: "midi", bytes: [0x90, 60, 100] });
```

### Controlling Native `sk3` from the Browser (HTTP / WebSocket)
When running native `sk3` with `--tcp 60440` (or `-H 60440`), the same port auto-senses Raw TCP, HTTP/1.1, and WebSocket:
```js
// HTTP POST a Skode command
await fetch("http://127.0.0.1:60440/", {
  method: "POST",
  body: "v0 f440 t\n",
});

// Or stream 40-byte / variable-length BOP frames over a binary WebSocket
const ws = new WebSocket("ws://127.0.0.1:60440/");
ws.binaryType = "arraybuffer";
```

---

## 3. BEAM Languages (Erlang / Elixir / Gleam / LFE)

`sk3` and the BEAM fit together naturally when you keep **OTP supervision, timing, and arrangement logic** in BEAM processes and let `sk3` handle **audio rendering** in its own OS process:

- **Never use a NIF for audio**: keep BEAM schedulers and `sk3`'s audio thread completely isolated.
- **Port (`sk3 -n`)**: Spawn `./build/sk3 -n` as an Erlang/Elixir `Port` for zero-networking local control over stdin/stdout (`-n` disables the interactive line editor specifically for subprocess mode).
- **UDP / TCP (`-p60440` / `--tcp 60440`)**: Send Skode text lines or binary **BOP** frames (`<<opcode:16-little, voice:16-signed-little, argc:8, flags:8, 0:16, args/binary>>`).

### Elixir — `Port` + UDP BOP
```elixir
# 1. Local subprocess control via Port (-n disables interactive uedit)
port = Port.open({:spawn_executable, "/path/to/sk3"}, [
  :binary, :use_stdio, {:line, 4096},
  {:args, ["-n", "-p60440"]}
])
Port.command(port, "v0 w1 f220 a-6 t\n")

# 2. High-rate parameter updates via UDP BOP (12 bytes for 1 float arg)
{:ok, sock} = :gen_udp.open(0, [:binary])
bop_frame = <<op_id::little-unsigned-16, 0::little-signed-16, 1::8, 0::8, 0::16, 880.0::little-float-32>>
:gen_udp.send(sock, {127, 0, 0, 1}, 60440, bop_frame)
```

### Erlang — `open_port` & `:gen_udp`
```erlang
Port = open_port({spawn_executable, "/path/to/sk3"},
                 [binary, use_stdio, {line, 4096}, {args, ["-n", "-p60440"]}]),
port_command(Port, <<"v0 w1 f220 a-6 t\n">>),

{ok, Sock} = gen_udp:open(0, [binary]),
Bop = <<OpId:16/little-unsigned, 0:16/little-signed, 1:8, 0:8, 0:16, 880.0:32/little-float>>,
gen_udp:send(Sock, {127, 0, 0, 1}, 60440, Bop).
```

### Gleam (via Erlang FFI)
```gleam
// In your Gleam module, wrap :gen_tcp / :gen_udp or erlang:open_port/2 via @external(erlang, ...)
// Build variable-length BOP frames directly with Gleam bit arrays:
pub fn bop_frame_1(opcode: Int, voice: Int, arg0: Float) -> BitArray {
  <<opcode:little-size(16), voice:little-size(16), 1:size(8), 0:size(8), 0:size(16), arg0:little-float-size(32)>>
}
```

### LFE (Lisp Flavored Erlang)
```lfe
(let ((port (erlang:open_port #(spawn_executable "/path/to/sk3")
                              '(binary use_stdio #(line 4096) #(args ("-n" "-p60440"))))))
  (erlang:port_command port #"v0 w1 f220 a-6 t\n"))

;; Binary BOP frame using LFE bitstring syntax
(let ((bop (binary (op-id (little unsigned 16))
                   (0 (little signed 16))
                   (1 (size 8)) (0 (size 8)) (0 (size 16))
                   (880.0 (little float 32)))))
  (gen_udp:send sock #(127 0 0 1) 60440 bop))
```

---

## 4. Python

Python works well with `sk3` in three modes: **live socket control**, **subprocess piping**, or **in-process `ctypes`**.

### Mode A: Live UDP/TCP Skode + BOP (Zero External Dependencies)
Start `sk3` with `-p60440 --tcp 60440`:
```python
import socket, struct

# 1. Send Skode lines over TCP
with socket.create_connection(("127.0.0.1", 60440)) as tcp:
    tcp.sendall(b"v0 w1 f220 a-6 t\n")

# 2. Stream BOP frames over UDP (variable-length: 8 + 4*argc bytes)
udp = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
def send_bop1(opcode: int, voice: int, val: float):
    pkt = struct.pack("<HhBBHf", opcode, voice, 1, 0, 0, val)
    udp.sendto(pkt, ("127.0.0.1", 60440))
```

### Mode B: Subprocess & Offline `.skb` Pipeline
```python
import subprocess

# Compile a .sk patch into a .skb cartridge
subprocess.run(["./build/sk3", "--export-skb", "demos/i_feel_love.sk", "out.skb"], check=True)

# Or drive headless sk3 over stdin
proc = subprocess.Popen(["./build/sk3", "-n"], stdin=subprocess.PIPE, text=True)
proc.stdin.write("v0 w1 f440 a-6 t\n")
proc.stdin.flush()
```

### Mode C: In-Process Embedding via `ctypes` (`libapi_shared.so`)
```python
import ctypes

lib = ctypes.CDLL("./build/libapi_shared.so")
lib.skred_command.argtypes = [ctypes.c_char_p]
lib.skred_command.restype = ctypes.c_int

lib.skred_init(48000, 64, 128)
lib.skred_command(b"v0 w1 f220 a-6 t")
```
