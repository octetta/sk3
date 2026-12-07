#!/usr/bin/env python3
"""
mkpipeline.py — Build-time render pipeline validator & generator for SK3 v5.

Reads:
  - schema/synth/*.def       (state field symbol table: sv.<field>)
  - schema/pipeline/*.def    (declarative render stage DAG)

Validates:
  - Required stage metadata, cycle-free @depends DAG, and sv.* field references.

Emits:
  - src/gen/synth_pipeline_gen.inc  (phase-ordered pipeline schedule & macros)
"""

import argparse
import glob
import os
import re
import sys
from collections import defaultdict, deque
from typing import Dict, List, Set, Tuple

PHASE_ORDER = [
    "prepass",
    "frame_setup",
    "voice_dsp",
    "mix_effects",
    "output_routing",
]

LIST_TAGS = {
    "reads", "writes", "configures", "consumes", "produces", "depends",
    "early_exit", "branch", "condition", "active_when", "gate", "bypass_when",
}


def parse_synth_fields(synth_schema_dir: str) -> Set[str]:
    """Collect all @field names declared across schema/synth/*.def."""
    fields: Set[str] = set()
    for path in sorted(glob.glob(os.path.join(synth_schema_dir, "*.def"))):
        with open(path, "r", encoding="utf-8") as f:
            for line in f:
                m = re.match(r"^\s*@field\s+([A-Za-z0-9_]+)", line)
                if m:
                    fields.add(m.group(1))
    return fields


def parse_list_value(raw: str) -> List[str]:
    raw = raw.strip()
    if raw.startswith("[") and raw.endswith("]"):
        raw = raw[1:-1].strip()
    if not raw:
        return []
    return [tok.strip() for tok in raw.split(",") if tok.strip()]


def parse_pipeline_defs(pipeline_dir: str) -> List[Dict]:
    """Parse all @stage stanzas from schema/pipeline/*.def."""
    stages: List[Dict] = []
    current: Dict = {}

    for path in sorted(glob.glob(os.path.join(pipeline_dir, "*.def"))):
        with open(path, "r", encoding="utf-8") as f:
            for lineno, raw_line in enumerate(f, 1):
                line = raw_line.strip()
                if not line or line.startswith("#"):
                    continue
                m = re.match(r"^@([A-Za-z0-9_]+)\s*(.*)$", line)
                if not m:
                    raise ValueError(f"{path}:{lineno}: invalid directive: {line}")
                tag, val = m.group(1), m.group(2).strip()
                if tag == "stage":
                    if current:
                        stages.append(current)
                    current = {"id": val, "_file": path, "_line": lineno}
                else:
                    if not current:
                        raise ValueError(f"{path}:{lineno}: @{tag} before @stage")
                    if tag in LIST_TAGS:
                        current[tag] = parse_list_value(val)
                    else:
                        current[tag] = val

    if current:
        stages.append(current)
    return stages


def validate_and_sort(stages: List[Dict], synth_fields: Set[str]) -> Tuple[List[Dict], List[str]]:
    """Validate stage metadata, sv.* references, and topologically sort the DAG."""
    by_id: Dict[str, Dict] = {}
    order_index: Dict[str, int] = {}
    warnings: List[str] = []

    for idx, st in enumerate(stages):
        sid = st["id"]
        if sid in by_id:
            raise ValueError(f"Duplicate @stage '{sid}'")
        for req in ("title", "scope", "rate", "phase", "fn"):
            if not st.get(req):
                raise ValueError(f"@stage '{sid}' missing required @{req}")
        by_id[sid] = st
        order_index[sid] = idx

        # Cross-check sv.<field> references against schema/synth/*.def
        for key in ("reads", "writes"):
            for tok in st.get(key, []):
                if tok.startswith("sv."):
                    base = re.split(r"[\[\.]", tok[3:], maxsplit=1)[0]
                    if synth_fields and base not in synth_fields:
                        warnings.append(f"{sid}: @{key} references unknown sv.{base}")

    # Topological sort (Kahn's algorithm preserving declaration order)
    in_degree: Dict[str, int] = {sid: 0 for sid in by_id}
    adj: Dict[str, List[str]] = defaultdict(list)

    for sid, st in by_id.items():
        for dep in st.get("depends", []):
            if dep not in by_id:
                raise ValueError(f"@stage '{sid}' @depends on unknown stage '{dep}'")
            adj[dep].append(sid)
            in_degree[sid] += 1

    ready = sorted([sid for sid, deg in in_degree.items() if deg == 0], key=lambda s: order_index[s])
    sorted_ids: List[str] = []
    while ready:
        cur = ready.pop(0)
        sorted_ids.append(cur)
        for nxt in adj[cur]:
            in_degree[nxt] -= 1
            if in_degree[nxt] == 0:
                ready.append(nxt)
        ready.sort(key=lambda s: order_index[s])

    if len(sorted_ids) != len(by_id):
        stuck = [sid for sid, deg in in_degree.items() if deg > 0]
        raise ValueError(f"Dependency cycle involving stages: {', '.join(stuck)}")

    return [by_id[sid] for sid in sorted_ids], warnings


def emit_header(stages: List[Dict], out_path: str) -> None:
    """Emit phase-grouped static pipeline definitions to src/gen/synth_pipeline_gen.inc."""
    os.makedirs(os.path.dirname(out_path), exist_ok=True)
    by_phase: Dict[str, List[Dict]] = defaultdict(list)
    for st in stages:
        by_phase[st["phase"]].append(st)

    lines = [
        "/* Auto-generated by tools/mkpipeline.py — DO NOT EDIT */",
        "#ifndef SK3_SYNTH_PIPELINE_GEN_INC",
        "#define SK3_SYNTH_PIPELINE_GEN_INC",
        "",
        f"#define SK3_PIPELINE_STAGE_COUNT {len(stages)}",
        "",
    ]

    for phase in PHASE_ORDER:
        plist = by_phase.get(phase, [])
        upper = phase.upper()
        lines.append(f"/* Phase: {phase} ({len(plist)} stages) */")
        lines.append(f"#define SK3_PIPELINE_PHASE_{upper}(X) \\")
        for st in plist:
            parent = st.get("parent") or "none"
            lines.append(
                f"    X({st['id']}, {st['fn']}, {st['scope']}, {st['rate']}, {parent}) \\"
            )
        lines.append("    /* end phase */")
        lines.append("")
        if phase == "voice_dsp":
            lines.append("/* Top-level voice_dsp stages (sub-stages dispatched by parent) */")
            lines.append("#define SK3_PIPELINE_PHASE_VOICE_DSP_TOP(X) \\")
            for st in plist:
                if not st.get("parent"):
                    lines.append(
                        f"    X({st['id']}, {st['fn']}, {st['scope']}, {st['rate']}, none) \\"
                    )
            lines.append("    /* end phase */")
            lines.append("")

    lines.append("#endif /* SK3_SYNTH_PIPELINE_GEN_INC */")
    lines.append("")

    with open(out_path, "w", encoding="utf-8") as f:
        f.write("\n".join(lines))


def main() -> int:
    ap = argparse.ArgumentParser(description="SK3 build-time render pipeline generator")
    ap.add_argument("--synth-schema", default="schema/synth", help="Directory with synth *.def")
    ap.add_argument("--pipeline-schema", default="schema/pipeline", help="Directory with pipeline *.def")
    ap.add_argument("--out", default="src/gen/synth_pipeline_gen.inc", help="Generated C include path")
    ap.add_argument("--strict", action="store_true", help="Fail on unknown sv.* field warnings")
    args = ap.parse_args()

    synth_fields = parse_synth_fields(args.synth_schema)
    stages = parse_pipeline_defs(args.pipeline_schema)
    ordered, warnings = validate_and_sort(stages, synth_fields)

    for w in warnings:
        print(f"mkpipeline warning: {w}", file=sys.stderr)
    if args.strict and warnings:
        return 1

    emit_header(ordered, args.out)
    print(
        f"mkpipeline: validated {len(ordered)} stages against {len(synth_fields)} sv.* fields -> {args.out}"
    )
    return 0


if __name__ == "__main__":
    sys.exit(main())
