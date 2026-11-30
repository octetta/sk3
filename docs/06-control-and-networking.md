# Control and Networking

`sk3` features a built-in polymorphic network listener on TCP port **`60440`** (configurable via `-T<port>`) and optional UDP datagram listener.

---

## 1. Polymorphic TCP Server (Port 60440)

Operating on a single port, the server automatically inspects the first received packet on any connection and locks into one of three protocols:

```
                      [ Client Connects to Port 60440 ]
                                      │
                         First Packet Arrives (Probe)
                                      │
              ┌───────────────────────┴───────────────────────┐
              │                                               │
    Starts with HTTP Verb                            Starts with Skode
   (`GET`, `POST`, `OPTIONS`)                       (`v0`, `n60`, `?`)
              │                                               │
              ▼                                               ▼
       [ HTTP/1.1 Mode ]                            [ Raw TCP / ASCII ]
       • cURL, fetch()                              • Netcat (`nc`), Telnet
       • CORS enabled                               • Direct Forth REPL
              │
       `Upgrade: websocket`
              │
              ▼
    [ RFC 6455 WebSocket ]
    • Web apps & XY controllers
    • Text & Binary BOP frames
```

---

## 2. Using the Protocols

### Raw TCP (Interactive Shell)
Connect with netcat or telnet for an immediate zero-latency Forth REPL:
```bash
nc localhost 60440
v0 w2 n60 a0 l1
v0 ?
```

### HTTP/1.1 REST API
- **Command Execution**:
  ```bash
  curl -X POST http://localhost:60440/command -d "v0 w1 n64 a0 l1"
  ```
- **Engine Diagnostics**:
  ```bash
  curl http://localhost:60440/s
  ```

### WebSocket (RFC 6455)
Connect from a browser or Node.js:
```javascript
const ws = new WebSocket("ws://localhost:60440");
ws.onopen = () => {
    // Send text Forth commands
    ws.send("v0 k1200 q3.0");
};
```

---

## 3. Binary Opcode Protocol (BOP)

The **Binary Opcode Protocol (BOP)** provides microsecond-latency control with zero string tokenizer overhead. It is supported over:
- UDP datagrams
- WebSocket binary frames (Opcode `0x2`)
- C API direct dispatch (`skred_bop_dispatch`)

### Struct Memory Layout (40 Bytes)

```text
 0                   1                   2                   3
 0 1 2 3 4 5 6 7 8 9 0 1 2 3 4 5 6 7 8 9 0 1 2 3 4 5 6 7 8 9 0 1
+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+
|       Opcode (uint16_t)       |        Voice (int16_t)        |  Bytes 0..3
+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+
|  argc (uint8) | flags (uint8) |       Reserved (uint16_t)     |  Bytes 4..7
+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+
|                    args[0] (IEEE 754 Float32)                 |  Bytes 8..11
+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+
|                    args[1] (IEEE 754 Float32)                 |  Bytes 12..15
+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+
|                              ...                              |
+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+
|                    args[7] (IEEE 754 Float32)                 |  Bytes 36..39
```

- **Cache-Line Aligned**: 40 bytes fits inside a single 64-byte CPU cache line.
- **Variable Length Wire Framing**: Non-fixed frames truncate to `8 + (4 * argc)` bytes.
- **Silence on Success**: Zero return traffic on valid commands to prevent reverse network bufferbloat.
- **Batching**: Up to 64 BOP messages can be packed consecutively in a single UDP packet or WebSocket frame.

For complete wire flags and language bindings, see [reference/bop.md](file:///home/stewartj/book/sk3/reference/bop.md).
