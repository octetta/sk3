#!/usr/bin/env python3
"""Verify include-layer boundaries across sk3/src as decomposition phases progress."""
import argparse
import os
import re
import subprocess
import sys

INCLUDE_RE = re.compile(r'^\s*#\s*include\s+"([^"]+)"')

# Files assigned to each layer (evolved as splits occur in Phases 1..5).
LAYER_1_DSP = {
    "synth.c", "synth.h", "synth-internal.h", "synth-config.h", "synth-state.h",
    "synth-types.h", "synth-stages.h", "synth-ops.c", "synth-ops.h",
    "synth-voice.c", "synth-osc.c", "synth-filter.c", "synth-delay.c",
    "synth-wave.c", "synth-alloc.c", "synth-alloc.h",
    "automation-runtime.c", "automation-runtime.h", "automation-def.c", "automation-def.h",
}

LAYER_2_CLOCK = {
    "seq.c", "seq.h", "skqueue.c", "skqueue.h",
}

LAYER_3_RUNTIME = {
    "skode-opcode-exec.c", "skode-event.c", "skode-module.c", "skode-module.h",
}

LAYER_3_FRONTEND = {
    "skode.c", "skode-internal.h",
}

LAYER_CONTAINER_CORE = {
    "container.c", "container.h",
}

FORBIDDEN_IN_L1 = {
    "api.h", "seq.h", "container.h", "skode.h", "skode-internal.h",
    "skode-dict.h", "skode_dict_gen.h", "miniaudio.h", "midi.h",
    "http.h", "udp.h", "udp-events.h", "recorder.h", "scope-ipc.h",
}

FORBIDDEN_IN_L2 = {
    "api.h", "skode.h", "skode-internal.h", "skode-dict.h", "skode_dict_gen.h",
    "miniaudio.h", "midi.h", "http.h", "udp.h", "udp-events.h",
    "recorder.h", "scope-ipc.h",
}

FORBIDDEN_IN_CONTROL_EVENTS = {"api.h"}

FORBIDDEN_IN_L3_FRONTEND = {
    "miniaudio.h", "udp.h", "udp-events.h", "recorder.h", "scope-ipc.h",
}

FORBIDDEN_IN_CONTAINER_CORE = {
    "api.h", "skode.h", "skode-internal.h", "skode-dict.h", "skode_dict_gen.h",
    "miniaudio.h", "midi.h", "http.h", "udp.h", "udp-events.h",
    "recorder.h", "scope-ipc.h",
}

FORBIDDEN_SYM_PREFIXES_L1 = (
    "seq_", "skred_global_seq", "skode_", "skred_control_",
    "miniaudio", "ma_", "recorder_", "scope_ipc_", "udp_", "http_", "midi_",
)

FORBIDDEN_SYM_PREFIXES_L2 = (
    "skode_", "miniaudio", "ma_", "recorder_", "scope_ipc_", "udp_", "http_", "midi_",
)

FORBIDDEN_SYM_PREFIXES_L3A = (
    "ands_", "skode_compile_", "skode_dict_", "skode_program_push",
    "miniaudio", "ma_", "recorder_", "scope_ipc_", "udp_", "http_", "midi_",
)


def scan_archive_undefs(archive_path):
    if not os.path.isfile(archive_path):
        return []
    out = subprocess.check_output(["nm", "-u", archive_path], text=True, stderr=subprocess.DEVNULL)
    syms = set()
    for line in out.splitlines():
        parts = line.strip().split()
        if len(parts) >= 2 and parts[-2] == "U":
            syms.add(parts[-1])
    return sorted(syms)


def scan_includes(path):
    incs = []
    with open(path, "r", encoding="utf-8", errors="replace") as f:
        for idx, line in enumerate(f, 1):
            m = INCLUDE_RE.match(line)
            if m:
                incs.append((idx, os.path.basename(m.group(1))))
    return incs


def main():
    ap = argparse.ArgumentParser(description="Check sk3 include layer boundaries.")
    ap.add_argument("--src", default=os.path.join(os.path.dirname(__file__), "..", "src"))
    ap.add_argument("--phase", type=int, default=0,
                    help="Enforce boundaries for completed phase N (0=report only, 1=control-events, 2=+L1, 3=+L2)")
    ap.add_argument("--build", default=None,
                    help="Optional build directory containing libsk3_dsp.a and libsk3_clock.a for symbol audit")
    args = ap.parse_args()

    src_dir = os.path.abspath(args.src)
    violations = []

    for fname in sorted(os.listdir(src_dir)):
        if not (fname.endswith(".c") or fname.endswith(".h")):
            continue
        fpath = os.path.join(src_dir, fname)
        if not os.path.isfile(fpath):
            continue
        for line_no, inc in scan_includes(fpath):
            if fname == "control-events.h" and inc in FORBIDDEN_IN_CONTROL_EVENTS:
                violations.append((1, fname, line_no, inc, "control-events.h must not include api.h"))
            if fname in LAYER_1_DSP and inc in FORBIDDEN_IN_L1:
                violations.append((2, fname, line_no, inc, "Layer 1 DSP must not include upper/host header"))
            if fname in LAYER_2_CLOCK and inc in FORBIDDEN_IN_L2:
                violations.append((3, fname, line_no, inc, "Layer 2 Clock must not include Skode/host header"))
            if fname in LAYER_3_FRONTEND and inc in FORBIDDEN_IN_L3_FRONTEND:
                violations.append((4, fname, line_no, inc, "Layer 3 Skode front end must not include host driver/IO header"))
            if fname in LAYER_CONTAINER_CORE and inc in FORBIDDEN_IN_CONTAINER_CORE:
                violations.append((5, fname, line_no, inc, "Container core must not include Skode/host/API header"))

    active = [v for v in violations if v[0] <= args.phase]
    print(f"Boundary audit: {len(violations)} total pending, {len(active)} failing for --phase {args.phase}")
    for min_phase, fname, line_no, inc, msg in violations:
        tag = "FAIL" if min_phase <= args.phase else f"TODO(P{min_phase})"
        print(f"  [{tag}] {fname}:{line_no}: #include \"{inc}\" -- {msg}")

    sym_failures = 0
    if args.build:
        for lib_name, forbidden in (
            ("libsk3_dsp.a", FORBIDDEN_SYM_PREFIXES_L1),
            ("libsk3_clock.a", FORBIDDEN_SYM_PREFIXES_L2),
            ("libsk3_machine.a", FORBIDDEN_SYM_PREFIXES_L3A),
            ("sk3_machine_player", FORBIDDEN_SYM_PREFIXES_L3A),
        ):
            lib_path = os.path.join(os.path.abspath(args.build), lib_name)
            for sym in scan_archive_undefs(lib_path):
                if sym.startswith(forbidden):
                    print(f"  [FAIL] {lib_name}: forbidden undefined symbol '{sym}'")
                    sym_failures += 1
        print(f"Symbol audit ({args.build}): {sym_failures} failing")

    return 1 if (active or sym_failures) else 0


if __name__ == "__main__":
    sys.exit(main())
