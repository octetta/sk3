# SK3 Starter 20 Quick-Reference

SK3 has 400+ opcodes under the hood, plus legacy 1-letter AMY-style shortcuts. You only need these **20 everyday commands** to build synths, patterns, isolated multi-rack setups, and songs.

Type `/h 0` (or `[starter] /h`) inside `sk3` to print this cheat-sheet at any time.

---

## Sound (Voices)

| # | Readable | Short Alias | What it does | Example |
|---|---|---|---|---|
| 1 | `voice N` | `vN` | Select voice `N` | `voice 0` / `v0` |
| 2 | `wave W` | `wW` | Waveform (`0`=sine, `1`=saw, `2`=square, `3`=tri, `4`=noise) | `wave 1` / `w1` |
| 3 | `note N` | `nN` | MIDI note (`60`=C4). *Note: `m` is `mute`, not MIDI!* | `note 60` / `n60` |
| 4 | `freq HZ` | `fHZ` | Oscillator frequency in Hz | `freq 440` / `f440` |
| 5 | `amp DB` | `aDB` | Voice output level in dB | `amp -8` / `a-8` |
| 6 | `env A,D,S,R` | `eA,D,S,R` | ADSR envelope (`A/D/R` in seconds, `S` in `0..1`) | `env 0.005,0.15,0.2,0.1` |
| 7 | `vel V` | `lV` | Gate/trigger voice with normalized velocity `0..1` (`vel 0` releases) | `vel 0.8` / `l0.8` |
| 8 | `trig` | `T` | Retrigger envelope on active voice | `trig` |
| 9 | `mute 0\|1` | `m0\|1` | Mute (`1`) or unmute (`0`) active voice | `mute 1` |

## Patterns & Tempo

| # | Readable | Short Alias | What it does | Example |
|---|---|---|---|---|
| 10 | `tempo BPM` | `bpm`, `M` | Set global tempo in BPM | `tempo 120` |
| 11 | `pat P` | `pattern`, `yP` | Select pattern `P` | `pat 0` |
| 12 | `pat/len N` | `yl N` | Set pattern length in steps | `pat/len 8` |
| 13 | `[...] pat/step S` | `[...] xS` | Program step `S` of active pattern | `[v0 note 60 vel 0.8] pat/step 0` |
| 14 | `pat/run 0\|1` | `z0\|1` | Stop (`0`) or start (`1`) active pattern | `pat/run 1` |

## Containers, Scenes & Song

| # | Readable | What it does | Example |
|---|---|---|---|
| 15 | `[name] ctr! ID V P` | Allocate isolated container `ID` with `V` voices and `P` patterns | `[bass] ctr! 0 4 4` |
| 16 | `ctr ID` | Switch context into container `ID` (`ctr -1` returns to global) | `ctr 0` |
| 17 | `ctr/gain`, `ctr/mute`, `ctr/rate`, `ctr/track`, `ctr/load`, `ctr/free` | Mix, polymetric rate, track routing, transactional load, and cleanup | `ctr/rate 0 1.5` |
| 18 | `(p0 p1) scene/def S`, `scene/now S`, `scene/cue S` | Define and launch per-container Scenes | `(0 1) scene/def 0` |
| 19 | `song/step`, `song/chain`, `song/now`, `song/stop` | Coordinate multi-container Scene transitions in a global Song | `song/now 0` |

## Make Your Own Aliases

| # | Command | What it does | Example |
|---|---|---|---|
| 20 | `[target] [new] alias` | Create a container-scoped (or global) alias for any existing word | `[note] [pitch] alias` |

---

## 10-Line Starter Patch

```text
tempo 120
[bass] ctr! 0 4 4
ctr 0
voice 0 wave 1 amp -8 env 0.005,0.14,0.1,0.08
pat 0 %1 pat/len 8
[v0 note 36 vel 0.9] pat/step 0
[v0 note 36 vel 0.6] pat/step 3
[v0 note 43 vel 0.8] pat/step 6
pat/run 1
```
