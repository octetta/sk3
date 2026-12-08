# Cross-Version A/B Patch Suite (`patches/ab/`)

This directory contains pure `.sk` patches used by [ab_patch_tests.c](file:///home/stewartj/book/sk3/tests/ab_patch_tests.c) (`ctest` target `synth.ab-patches`) and [ab_compare.sh](file:///home/stewartj/book/sk3/tools/ab_compare.sh) (`make ab-compare`).

## Rules for keeping comparisons valid across `v3.1.0`, `v4.2.10`, and `v5+`
1. **Use opcodes supported since `v3.1.0`** (`w`, `n`/`f`, `N`, `a`, `p`, `j`, `k`, `q`, `t`/`kt`/`ct`/`pt`/`pwt`, `te`/`fte`/`cte`, `F`/`FF`/`FB`, `c`/`cd`, `HS`, `XM`, `PW`/`pwd`, `A`, `h`, `bc`, `g`, `DS`/`DL`/`DD`/`DP`/`ds`, `gen!`, `~` defer). Put `v4+`-only `aa` / `auto!` patches in a separate directory so historical tags never fail to parse `patches/ab/`.
2. **Optional `# @ab` header metadata** (ignored by interactive `sk3` since it is a comment):
   - `# @ab seconds=2.0` — render duration in seconds
   - `# @ab release=1.2 voices=0,1` — optional forced `v<n> off` release point (omit when the patch releases itself via `~`)
3. **Running A/B comparisons:**
   - Default 3-way comparison (`v3.1.0`, `v4.2.10`, `HEAD`): `make ab-compare`
   - Custom refs: `make ab-compare AB_REFS="v4.2.10 HEAD"`
   - Output reports per-patch CPU time, realtime multiplier, peak RSS (`getrusage`), sample-level `SNR`, RMS envelope cosine similarity (`env`), and phase-invariant STFT magnitude cosine similarity (`spec`).
