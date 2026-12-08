#!/usr/bin/env bash
set -euo pipefail

# Cross-version A/B comparison for sk3 (CPU, peak RSS, and WAV similarity).
# Usage: ./tools/ab_compare.sh [--markdown <path>] [ref1 ref2 ...]
# Defaults to: v3.1.0 v4.2.10 HEAD

REPO_ROOT="$(cd "$(dirname "$0")/.." && pwd)"
MD_PATH="${AB_REPORT:-}"
REFS=()

while [ $# -gt 0 ]; do
    case "$1" in
        --markdown)
            MD_PATH="${2:-}"
            shift 2
            ;;
        *)
            REFS+=("$1")
            shift
            ;;
    esac
done

if [ ${#REFS[@]} -eq 0 ]; then
    REFS=("v3.1.0" "v4.2.10" "HEAD")
fi

TMP_BASE="$(mktemp -d /tmp/sk3_ab_XXXXXX)"
cleanup() {
    for ref in "${REFS[@]}"; do
        wt="$TMP_BASE/wt_${ref//\//_}"
        if [ -d "$wt" ]; then
            git -C "$REPO_ROOT" worktree remove --force "$wt" >/dev/null 2>&1 || true
        fi
    done
    rm -rf "$TMP_BASE"
}
trap cleanup EXIT

DIFF_BIN="$TMP_BASE/ab_wav_diff"
cc -O2 "$REPO_ROOT/tools/ab_wav_diff.c" -lm -o "$DIFF_BIN"

REPORT_TXT="$TMP_BASE/report.txt"
WAV_DIRS=()

{
    for ref in "${REFS[@]}"; do
        safe="${ref//\//_}"
        wt="$TMP_BASE/wt_$safe"
        wav_dir="$TMP_BASE/wav_$safe"
        bin="$TMP_BASE/ab_$safe"
        sha="$(git -C "$REPO_ROOT" rev-parse --short "$ref" 2>/dev/null || echo "$ref")"
        mkdir -p "$wav_dir"

        if [ "$ref" = "HEAD" ] && [ -f "$REPO_ROOT/build/ab_patch_tests" ]; then
            echo "=== $ref ($sha, current workspace build) ==="
            "$REPO_ROOT/build/ab_patch_tests" "$REPO_ROOT/patches/ab" --out-dir "$wav_dir"
        else
            git -C "$REPO_ROOT" worktree add --detach "$wt" "$ref" >/dev/null
            make -C "$wt" gen >/dev/null
            cmake -S "$wt" -B "$wt/build" -DCMAKE_BUILD_TYPE=Release >/dev/null
            cmake --build "$wt/build" --target api -j4 >/dev/null
            cc -O3 -DNDEBUG -I"$wt/src" -I"$wt/src/gen" \
                "$REPO_ROOT/tests/ab_patch_tests.c" "$wt/build/libapi.a" \
                -lm -lpthread -ldl -lasound -o "$bin"
            echo "=== $ref ($sha) ==="
            "$bin" "$REPO_ROOT/patches/ab" --out-dir "$wav_dir"
        fi
        WAV_DIRS+=("$wav_dir")
    done

    for ((i = 0; i + 1 < ${#REFS[@]}; i++)); do
        echo "=== WAV DIFF: ${REFS[$i]} vs ${REFS[$((i + 1))]} ==="
        "$DIFF_BIN" "${WAV_DIRS[$i]}" "${WAV_DIRS[$((i + 1))]}"
    done
} | tee "$REPORT_TXT"

if [ -n "$MD_PATH" ]; then
    mkdir -p "$(dirname "$MD_PATH")"
    {
        echo "# SK3 Cross-Version A/B Report"
        echo ""
        echo "- **Refs:** \`${REFS[*]}\`"
        echo "- **Generated:** $(date -u +%Y-%m-%dT%H:%M:%SZ)"
        echo ""
        echo '```text'
        cat "$REPORT_TXT"
        echo '```'
    } > "$MD_PATH"
    echo "Wrote $MD_PATH"
fi
