# SK3 Starter 20 Quick-Reference

SK3 has 400+ opcodes under the hood, plus legacy 1-letter AMY-style shortcuts. You only need these **20 everyday commands** to build synths, patterns, isolated multi-rack setups, and songs.

Type `/h 0` (or `[starter] /h`) inside `sk3` to print this cheat-sheet at any time.

---

## Sound (Voices)

| # | Readable | Short Alias | What it does | Example |
|---|---|---|---|---|
| 1 | `voice N` | `vN` | Select voice `N` | `voice 0` / `v0` |
| 2 | `wave W` | `wW` | Waveform (`0`=`SIN`, `1`=`SQR`, `2`=`SAW`, `3`=`SAW_UP`, `4`=`TRI`, `5`=`NOISE`) | `wave SAW` / `w2` |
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
| 13 | `[...] step S` | `pat/step`, `xS` | Program step `S` of active pattern | `[v0 note 60 vel 0.8] step 0` |
| 14 | `pat/run 0\|1` | `z0\|1` | Stop (`0`) or start (`1`) active pattern | `pat/run 1` |

## Racks (Containers), Scenes & Song

| # | Readable | Short Alias | What it does | Example |
|---|---|---|---|---|
| 15 | `[name] rack! ID V P` | `ctr!` | Allocate isolated rack `ID` with `V` voices and `P` patterns | `[bass] rack! 0 4 4` |
| 16 | `rack ID` | `ctr` | Switch context into rack `ID` (`rack -1` returns to global) | `rack 0` |
| 17 | `rack/load`, `rack/gain`, `rack/mute`, `rack/rate`, `rack/track`, `rack/free`, `rack?` | `ctr/*` | Load `.sk` rack, mix, polymetric rate, track routing, and cleanup | `[demos/racks/909_kit.sk] rack/load 0` |
| 18 | `(p0 p1) scene/def S`, `scene/now S`, `scene/cue S` | `scene_*` | Define and launch per-rack Scenes | `(0 1) scene/def 0` |
| 19 | `song/step`, `song/chain`, `song/now`, `song/stop` | `song_*` | Coordinate multi-rack Scene transitions in a global Song | `song/now 0` |

## Make Your Own Aliases

| # | Command | What it does | Example |
|---|---|---|---|
| 20 | `[target] [new] alias` | Create a rack-scoped (or global) alias for any existing word | `[note] [pitch] alias` |

---

## Named Constants (Prefix or Postfix)

Use uppercase names anywhere a target, waveform, LFO shape, or filter mode number is expected — in both prefix (`lfo FILT 2 500 TRI`, `env FILT 0.01 0.2`, `w SAW`, `j LP`) and postfix (`FILT 2 500 TRI lfo`) order, including inside compiled pattern steps:

- **Modulation targets (`env`, `lfo`, `menv`):** `AMP`=`0`, `FILT`=`1`, `PITCH`=`2`, `CZ`=`3`, `PWM`=`4`, `PAN`=`5`, `RES`=`6`, `NMIX`=`7`, `DELAY`=`8`
- **Waveforms & LFO shapes (`w`, `lfo`):** `SIN`/`SINE`=`0`, `SQR`/`PULSE`=`1`, `SAW`=`2`, `SAW_UP`=`3`, `TRI`=`4`, `NOISE`=`5` *(osc only)*
- **Filter modes (`j`):** `LP`=`1`, `HP`=`2`, `BP`=`3`, `NOTCH`=`4`
- **Your own constants:** `60 [ROOT] const` (or `[ROOT] 60 const`) defines a rack-scoped (or global) constant; type `const` or `const?` to list all constants, or `print ROOT` / `print FILT` to print any value.

---

## Handy Everyday Shortcuts (`noun`, `noun/sub`, `noun?`)

- **Filter:** `filt` (`j`), `cut` (`k`), `res`/`rez` (`q`), `drive` (`jd`), `filt/key` (`jk`), `filt/depth` (`kd`), `fold` (`wf`)
- **Osc & Mod:** `detune` (`N`), `ratio` (`fr`), `bend` (`fb`), `width` (`pw`), `cz` (`c`), `glide` (`g`), `sync` (`HS`), `smooth` (`s`), `shold` (`h`), `nmix` (`nm`), `fm` (`F`), `fm/fb` (`FB`), `pm` (`C`), `ring` (`XM`), `am` (`A`), `pwm` (`PW`), `pitch/depth` (`pd`), `cz/depth` (`cd`)
- **Voice & Inspection (`noun?`):** `vol` (`V`), `panic` (`O`), `reset` (`S`), `vcopy` (`>`), `vname` (`vt`), `voice?` (`?`), `voice/full?`, `voices?` (`??`, pass `1` for verbose), `voices/names?` (`???`)
- **FX, Tracks & Scope:** `delay`, `delay/ms`, `delay/sync`, `delay/damp`, `delay/freeze`, `delay/grit`, `delay/ping`, `delay/send` (`ds`/`dsend`), `delay?` (`DL?`), `chorus`, `chorus/send` (`csend`), `reverb`, `reverb/send` (`rsend`), `track` (`r`), `track/vol` (`rv`), `track?` (`?r`), `scope/on`, `scope/off`, `scope/msg`, `scope?`
- **Patterns, Streams, Vars & REPL:** `step` (`x`), `pat/div` (`%`), `pat/mute` (`ym`), `pat/cue` (`zq`), `pat/goto` (`zg`), `pat/clear` (`Y`), `pat/all` (`Z`), `pat?` (`ys`), `pats?` (`Z?`), `pat/rew` (`Z!`), `pat/name` (`yt`), `pat/add` (`xa`), `ratchet` (`z*`), `stream/set..gen`, `stream?` (`?S`), `var` (`=`), `var?`, `var/data` (`=d`), `sys?` (`GS`), `sys/audio?`, `sys/stats?`, `help` (`/h`), `quit` (`/q`), `load` (`/l`), `wload` (`/w`)

---

## 10-Line Starter Patch

```text
tempo 120
[bass] rack! 0 4 4
rack 0
voice 0 wave SAW filt LP cut 800 res 3 amp -8 env AMP 0.005 0.14 0.1 0.08
pat 0 pat/div 1 pat/len 8
[v0 note 36 vel 0.9] step 0
[v0 note 36 vel 0.6] step 3
[v0 note 43 vel 0.8] step 6
pat/run 1
```
