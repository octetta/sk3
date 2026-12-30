# SKB Binary Cartridges (`.skb`)

`.skb` is sk3's self-contained binary cartridge format (`SKB1` uncompressed, `SKBZ` zlib-compressed via `miniz`). It captures a compiled instrument, drum kit, or full multi-scene performance — voice patches, sample waves, compiled pattern step-ops, scene chains, FX bus settings, and transport defaults — so it can be loaded and played without running the Skode parser or compiler.

---

## 1. What Is Inside a `.skb` File

A `.skb` file starts with an 8-byte header (`SKB1` + version `1`, or `SKBZ` + version `1` wrapping a zlib-compressed `SKB1` stream) followed by typed binary records:

| Record | Purpose |
| --- | --- |
| `SKB_REC_INIT_OP` | Initial voice/DSP parameter ops |
| `SKB_REC_VOICE_PATCH` | Complete voice configuration (wave slot, ADSR, multimode filter, FM/AM/CZ/ring mod, glissando, envelopes, voice links, pan, FX sends) |
| `SKB_REC_VOICE_NAME` | Human-readable voice labels (used by live trigger pads and racks) |
| `SKB_REC_VOICE_GRAIN` | Granular synthesis parameters (`enable`, `size_ms`, `pitch`, `tempo`, `jitter_ms`) |
| `SKB_REC_WAVE` / `SKB_REC_WAVE_I16` | Audio wave tables (`float32` or peak-normalized `int16` PCM with sample rate and one-shot flag) |
| `SKB_REC_PATTERN` | Pre-compiled pattern steps (`SKB_MAX_OPS_PER_STEP` voice/op/value tuples per step), modulo, length, and title |
| `SKB_REC_SCENE` | Scene lane assignments, loop count, next-scene chaining, and title |
| `SKB_REC_TRANSPORT` | Default BPM, master volume (dB), and initial scene |
| `SKB_REC_FX` | Chorus, reverb, master limiter, and delay bus parameters |

---

## 2. Exporting, Inspecting, Decompiling, and Playing from the CLI

Compile any `.sk` file into a `.skb` cartridge:

```bash
./build/sk3 --export-skb demos/i_feel_love.sk i_feel_love.skb
```

Inspect or decompile a `.skb` cartridge back into runnable `.sk`:

```bash
./build/sk3 --inspect-skb i_feel_love.skb
./build/sk3 --decompile-skb i_feel_love.skb --wave-dir waves > i_feel_love_restored.sk
```

Play a `.skb` cartridge directly with the `sk3` binary:

```bash
./build/sk3 i_feel_love.skb
```

---

## 3. Loading `.skb` Cartridges into Containers and Racks

Because `.skb` files store virtual voice, wave, pattern, and scene indices starting from `0`, `skred_bundle_load_ex()` accepts a `skb_remap_t` table (`voice`, `wave`, `pattern`, `scene`, `scene_now`, and `skip_global_transport`).

When you load a `.skb` into an isolated container (for example via `ctr/load` / `sk_container_load_file()`):

1. `skred_bundle_inspect_counts()` scans the cartridge to determine how many virtual voices and patterns it uses.
2. The container system allocates isolated physical voice, wave, pattern, and scene slots (via `sk_container_xlat_*`).
3. `skred_bundle_load_ex()` remaps every patch, wave, pattern step-op, voice link, modulation source, and scene reference into those physical slots while leaving global tempo and master volume untouched (`skip_global_transport = 1`).

This allows `.skb` files to act as shareable **instrument/patch sets**, **drum kits**, or **self-contained loops** inside multi-container racks alongside live `.sk` code without slot collisions.

---

## 4. `skred_player.wasm` and `player-card.html`

The WebAssembly build (`bash wasm/mkwasm`) produces two AudioWorklet modules:

- **`skred_worklet_engine.wasm`** (and threaded **`skred_api.wasm`**) — Full Skode + DSP + sequencer engine for live-coding `.sk` scripts.
- **`skred_player.wasm`** — Lightweight cartridge player that links the DSP kernel, clock/event sequencer, and `skred_bundle` loader without the Skode parser/compiler front end.

`wasm/player-card.html` embeds `skred_player.wasm` into a self-contained web player with:

- Transport controls (Play, Pause/Resume, Stop, and Panic).
- Scene cueing and active-scene status.
- Live drum/voice trigger pads populated from `SKB_REC_VOICE_NAME` / configured voices.
- Master tempo and volume controls.

---

## 5. C API Entry Points

Declared in [skred_bundle.h](../src/skred_bundle.h) and [api.h](../src/api.h):

- `skred_bundle_player_create(skred_dsp_t *dsp)` / `skred_bundle_player_destroy(...)`
- `skred_bundle_inspect_counts(data, len, &voices, &patterns)`
- `skred_bundle_load(player, data, len)`
- `skred_bundle_load_ex(player, data, len, &remap)`
- `skred_bundle_load_into_container(ctr_id, data, len)`
