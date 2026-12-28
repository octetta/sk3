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


def md_to_html(md: str, pikchr_bin: str | None = None) -> str:
    lines = md.splitlines()
    out = []
    in_code = False
    code_lang = ""
    code_buf: list[str] = []
    in_list = False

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

    for line in lines:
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
            continue

        if in_code:
            code_buf.append(line)
            continue

        if line.startswith("---"):
            flush_list()
            out.append("<hr>")
        elif line.startswith("### "):
            flush_list()
            out.append(f"<h3>{inline_fmt(line[4:])}</h3>")
        elif line.startswith("## "):
            flush_list()
            out.append(f"<h2>{inline_fmt(line[3:])}</h2>")
        elif line.startswith("# "):
            flush_list()
            out.append(f"<h1>{inline_fmt(line[2:])}</h1>")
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

    flush_list()
    return "\n".join(out)


def main() -> int:
    pikchr_bin = sys.argv[1] if len(sys.argv) > 1 else "./tools/pikchr"
    arch_md = Path("docs/ARCHITECTURE.md").read_text()
    ref_md = Path("reference/REFERENCE.md").read_text() if Path("reference/REFERENCE.md").exists() else ""
    pipe_svg = Path("reference/pipeline-pikchr.svg").read_text() if Path("reference/pipeline-pikchr.svg").exists() else ""

    arch_html = md_to_html(arch_md, pikchr_bin=pikchr_bin)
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
  h1, h2, h3 {{ margin-top: 1.8rem; }}
  code {{ font-family: ui-monospace, SFMono-Regular, Menlo, monospace; font-size: 0.92em; }}
  pre {{ overflow-x: auto; padding: 0.9rem; border-radius: 6px; background: rgba(127,127,127,0.12); }}
  .diagram {{ margin: 1.2rem 0; overflow-x: auto; }}
  .diagram svg {{ max-width: 100%; height: auto; }}
  hr {{ border: 0; border-top: 1px solid rgba(127,127,127,0.3); margin: 2rem 0; }}
  nav {{ display: flex; gap: 1rem; flex-wrap: wrap; margin-bottom: 1.5rem; font-size: 0.95rem; }}
</style>
</head>
<body>
<nav>
  <a href="#architecture">Architecture</a>
  <a href="#pipeline">DSP Render Pipeline</a>
  <a href="#reference">Skode Reference</a>
</nav>
<section id="architecture">
{arch_html}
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
