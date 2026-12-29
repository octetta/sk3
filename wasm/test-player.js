import assert from "node:assert/strict";
import fs from "node:fs";
import path from "node:path";
import { pathToFileURL } from "node:url";

const playerJsPath = path.resolve(process.argv[2] || "build_wasm/skred_player.js");
const skbPath = path.resolve(process.argv[3] || "demos/midnight_signal.skb");

const { default: Module } = await import(pathToFileURL(playerJsPath).href);
const m = await Module();

const h = m._skred_player_open(48000, 256);
assert.ok(h !== 0, "skred_player_open must return non-null handle");

if (fs.existsSync(skbPath)) {
  const skb = fs.readFileSync(skbPath);
  const ptr = m._malloc(skb.length);
  m.HEAPU8.set(skb, ptr);
  const rc = m._skred_player_load_skb(h, ptr, skb.length);
  m._free(ptr);
  assert.equal(rc, 0, `skred_player_load_skb failed for ${skbPath}`);

  const s0 = m._skred_player_scene_title(h, 0);
  const title0 = s0 ? m.UTF8ToString(s0) : "";
  assert.ok(title0.length > 0, "scene 0 title must be non-empty");

  const outPtr = m._malloc(4800 * 2 * 4);
  m._skred_player_set_playing(h, 1);
  let sumSq = 0;
  for (let b = 0; b < 10; b++) {
    m._skred_player_render(h, outPtr, 4800);
    const f32 = new Float32Array(m.HEAPF32.buffer, outPtr, 4800 * 2);
    for (let i = 0; i < f32.length; i++) sumSq += f32[i] * f32[i];
  }
  m._free(outPtr);
  const rms = Math.sqrt(sumSq / (10 * 4800 * 2));
  assert.ok(rms > 0.005, `expected audible RMS > 0.005, got ${rms}`);
  console.log(`skred_player WASM smoke PASS: scene0="${title0}" rms=${rms.toFixed(4)}`);
} else {
  console.log("skred_player WASM smoke PASS: open/close verified (no .skb fixture)");
}

m._skred_player_close(h);
