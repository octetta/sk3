#!/usr/bin/env python3
"""
Weave docs/ARCHITECTURE.md (with pikchr SVG diagrams), reference/pipeline-pikchr.svg,
and reference/REFERENCE.md into a self-contained offline HTML handbook (docs/handbook.html).
"""
import html
import re
import subprocess
import sys
from pathlib import Path


def render_pikchr(src: str, pikchr_bin: str) -> str:
    r = subprocess.run(
        [pikchr_bin, "--svg-only", "-"],
        input=src,
        text=True,
        capture_output=True,
        check=True,
    )
    return r.stdout


def _split_table_row(line: str) -> list[str]:
    s = line.strip()
    if s.startswith("|"):
        s = s[1:]
    if s.endswith("|"):
        s = s[:-1]
    return [cell.strip() for cell in s.split("|")]


def _is_table_sep(line: str) -> bool:
    s = line.strip()
    if "|" not in s:
        return False
    cells = _split_table_row(s)
    return bool(cells) and all(re.fullmatch(r":?-{2,}:?", c) for c in cells)


def _col_aligns(sep_line: str) -> list[str]:
    aligns = []
    for c in _split_table_row(sep_line):
        if c.startswith(":") and c.endswith(":"):
            aligns.append("center")
        elif c.endswith(":"):
            aligns.append("right")
        else:
            aligns.append("left")
    return aligns


def md_to_html(md: str, pikchr_bin: str | None = None) -> str:
    lines = md.splitlines()
    out = []
    in_code = False
    code_lang = ""
    code_buf: list[str] = []
    in_list = False
    i = 0

    def flush_list():
        nonlocal in_list
        if in_list:
            out.append("</ul>")
            in_list = False

    def inline_fmt(text: str) -> str:
        esc = html.escape(text)
        esc = re.sub(r"`([^`]+)`", r"<code>\1</code>", esc)
        esc = re.sub(r"\*\*([^*]+)\*\*", r"<strong>\1</strong>", esc)
        esc = re.sub(r"\[([^\]]+)\]\(([^)]+)\)", r'<a href="\2">\1</a>', esc)
        return esc

    while i < len(lines):
        line = lines[i]
        if line.startswith("```"):
            flush_list()
            if not in_code:
                in_code = True
                code_lang = line[3:].strip()
                code_buf = []
            else:
                body = "\n".join(code_buf)
                if code_lang == "pikchr" and pikchr_bin:
                    svg = render_pikchr(body, pikchr_bin)
                    out.append(f'<div class="diagram">{svg}</div>')
                else:
                    out.append(f"<pre><code>{html.escape(body)}</code></pre>")
                in_code = False
                code_lang = ""
            i += 1
            continue

        if in_code:
            code_buf.append(line)
            i += 1
            continue

        # Markdown table: header row + separator row
        if (
            "|" in line
            and i + 1 < len(lines)
            and _is_table_sep(lines[i + 1])
        ):
            flush_list()
            headers = _split_table_row(line)
            aligns = _col_aligns(lines[i + 1])
            out.append("<table><thead><tr>")
            for idx, h in enumerate(headers):
                al = aligns[idx] if idx < len(aligns) else "left"
                out.append(f'<th style="text-align:{al}">{inline_fmt(h)}</th>')
            out.append("</tr></thead><tbody>")
            i += 2
            while i < len(lines) and "|" in lines[i] and lines[i].strip():
                cells = _split_table_row(lines[i])
                out.append("<tr>")
                for idx in range(max(len(headers), len(cells))):
                    val = cells[idx] if idx < len(cells) else ""
                    al = aligns[idx] if idx < len(aligns) else "left"
                    out.append(f'<td style="text-align:{al}">{inline_fmt(val)}</td>')
                out.append("</tr>")
                i += 1
            out.append("</tbody></table>")
            continue

        m_head = re.match(r"^(#{1,6})\s+(.*)$", line)
        if m_head:
            flush_list()
            level = len(m_head.group(1))
            out.append(f"<h{level}>{inline_fmt(m_head.group(2))}</h{level}>")
        elif line.startswith("---"):
            flush_list()
            out.append("<hr>")
        elif line.startswith("- "):
            if not in_list:
                out.append("<ul>")
                in_list = True
            out.append(f"<li>{inline_fmt(line[2:])}</li>")
        elif line.strip() == "":
            flush_list()
        else:
            flush_list()
            out.append(f"<p>{inline_fmt(line)}</p>")

        i += 1

    flush_list()
    return "\n".join(out)


def extract_stage_index_md(src_dir: Path) -> str:
    """Extract @stage docblocks from src/*.c and src/*.h into a Markdown index table."""
    if not src_dir.is_dir():
        return ""
    rows = []
    stage_re = re.compile(r"/\*\s*@stage\s+(\S+)(.*?)\*/", re.DOTALL)
    tag_re = re.compile(r"@(\w+)\s+(.+)")
    for path in sorted(list(src_dir.glob("*.c")) + list(src_dir.glob("*.h"))):
        text = path.read_text(encoding="utf-8", errors="replace")
        for m in stage_re.finditer(text):
            stage_id = m.group(1).strip()
            line_no = text[:m.start()].count("\n") + 1
            meta: dict[str, str] = {}
            for tm in tag_re.finditer(m.group(2)):
                meta[tm.group(1).strip()] = tm.group(2).strip()
            rows.append((
                stage_id,
                f"{path.name}:{line_no}",
                meta.get("title", ""),
                meta.get("scope", ""),
                meta.get("rate", ""),
                meta.get("phase", ""),
            ))
    if not rows:
        return ""
    lines = [
        "# Code Stage Index",
        "",
        "Automatically extracted from `@stage` docblocks in `src/*.c` and `src/*.h`.",
        "",
        "| Stage | Location | Title | Scope | Rate | Phase |",
        "| :--- | :--- | :--- | :--- | :--- | :--- |",
    ]
    for sid, loc, title, scope, rate, phase in rows:
        lines.append(f"| `{sid}` | `{loc}` | {title} | `{scope}` | `{rate}` | `{phase}` |")
    return "\n".join(lines)


def main() -> int:
    pikchr_bin = sys.argv[1] if len(sys.argv) > 1 else "./tools/pikchr"
    arch_md = Path("docs/ARCHITECTURE.md").read_text()
    internals_md = Path("docs/INTERNALS.md").read_text() if Path("docs/INTERNALS.md").exists() else ""
    stages_md = extract_stage_index_md(Path("src"))
    ref_md = Path("reference/REFERENCE.md").read_text() if Path("reference/REFERENCE.md").exists() else ""
    pipe_svg = Path("reference/pipeline-pikchr.svg").read_text() if Path("reference/pipeline-pikchr.svg").exists() else ""

    arch_html = md_to_html(arch_md, pikchr_bin=pikchr_bin)
    internals_html = md_to_html(internals_md, pikchr_bin=pikchr_bin) if internals_md else ""
    stages_html = md_to_html(stages_md, pikchr_bin=None) if stages_md else ""
    ref_html = md_to_html(ref_md, pikchr_bin=None) if ref_md else ""

    page = f"""<!doctype html>
<html lang="en">
<head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width, initial-scale=1">
<title>SK3 Offline Architecture &amp; Reference Handbook</title>
<style>
  :root {{ color-scheme: light dark; }}
  body {{
    font-family: system-ui, -apple-system, sans-serif;
    max-width: 1040px;
    margin: 2rem auto;
    padding: 0 1.25rem 4rem;
    line-height: 1.55;
  }}
  h1, h2, h3, h4, h5, h6 {{ margin-top: 1.6rem; margin-bottom: 0.5rem; }}
  h4 {{ font-size: 1.02rem; }}
  h5, h6 {{ font-size: 0.94rem; opacity: 0.9; }}
  code {{ font-family: ui-monospace, SFMono-Regular, Menlo, monospace; font-size: 0.92em; }}
  pre {{ overflow-x: auto; padding: 0.9rem; border-radius: 6px; background: rgba(127,127,127,0.12); }}
  table {{ border-collapse: collapse; width: 100%; margin: 1rem 0; font-size: 0.94rem; }}
  th, td {{ border: 1px solid rgba(127,127,127,0.3); padding: 0.45rem 0.65rem; }}
  th {{ background: rgba(127,127,127,0.12); font-weight: 600; }}
  .diagram {{
    margin: 1.2rem 0;
    padding: 0.75rem;
    overflow-x: auto;
    background: #ffffff;
    color: #111111;
    border: 1px solid rgba(127,127,127,0.25);
    border-radius: 8px;
  }}
  .diagram svg {{ max-width: 100%; height: auto; display: block; margin: 0 auto; }}
  hr {{ border: 0; border-top: 1px solid rgba(127,127,127,0.3); margin: 2rem 0; }}
  nav {{ display: flex; gap: 1rem; flex-wrap: wrap; margin-bottom: 1.5rem; font-size: 0.95rem; }}
</style>
</head>
<body>
<nav>
  <a href="#architecture">Architecture</a>
  <a href="#internals">Program Narrative &amp; Invariants</a>
  <a href="#stages">Code Stage Index</a>
  <a href="#pipeline">DSP Render Pipeline</a>
  <a href="#reference">Skode Reference</a>
</nav>
<section id="architecture">
{arch_html}
</section>
<hr>
<section id="internals">
{internals_html}
</section>
<hr>
<section id="stages">
{stages_html}
</section>
<hr>
<section id="pipeline">
<h2>DSP Render Pipeline (<code>schema/pipeline/*.def</code>)</h2>
<div class="diagram">{pipe_svg}</div>
</section>
<hr>
<section id="reference">
{ref_html}
</section>
</body>
</html>
"""
    Path("docs/handbook.html").write_text(page)
    print(f"Generated docs/handbook.html ({len(page)} bytes)")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
