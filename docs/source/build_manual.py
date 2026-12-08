#!/usr/bin/env python3
"""Build SHADOW-PRISM-241-Manual-CN-EN.pdf from manual.md (same folder).

Requires: weasyprint + markdown (e.g. in a venv:
  python3 -m venv pdfvenv && pdfvenv/bin/pip install weasyprint markdown)
Run:  pdfvenv/bin/python build_manual.py
The preview image is referenced from ../../preview/pfd_preview.png
relative to this script, so keep the archive folder layout intact.
"""
import pathlib
import markdown
from weasyprint import HTML

HERE = pathlib.Path(__file__).resolve().parent
SRC = HERE / "manual.md"
OUT = HERE.parent / "SHADOW-PRISM-241-Manual-CN-EN.pdf"

CSS = """
@page {
  size: A4;
  margin: 18mm 16mm 16mm 16mm;
  @bottom-center { content: "SHADOW PRISM 241 · 设计与使用手册 / Design & User Manual · " counter(page) " / " counter(pages);
                   font-family: 'Noto Sans CJK SC', sans-serif; font-size: 8pt; color: #8a94a6; }
}
* { box-sizing: border-box; }
body { font-family: 'Noto Sans CJK SC', 'Noto Sans', sans-serif; color: #1c2430;
       font-size: 10.2pt; line-height: 1.62; margin: 0; }
h1 { font-size: 19pt; line-height: 1.3; color: #0b3b6e; margin: 0 0 2mm; }
h1 + h1 { margin-top: 0; }
h2 { font-size: 14.5pt; color: #0b3b6e; border-bottom: 2.5px solid #0f6cbd;
     padding-bottom: 1.2mm; margin: 8mm 0 3mm; page-break-after: avoid; }
h3 { font-size: 11.5pt; color: #0f4c81; margin: 5mm 0 2mm; page-break-after: avoid; }
p { margin: 0 0 2.6mm; text-align: justify; }
ul, ol { margin: 1mm 0 3mm 5mm; padding-left: 5mm; }
li { margin-bottom: 1.2mm; }
table { width: 100%; border-collapse: collapse; margin: 3mm 0 4mm; font-size: 9.2pt;
        page-break-inside: auto; }
th { background: #0f4c81; color: #fff; text-align: left; padding: 1.8mm 2mm; }
td { border: 1px solid #d5dde7; padding: 1.8mm 2mm; vertical-align: top; }
tr:nth-child(even) td { background: #f4f8fc; }
tr { page-break-inside: avoid; }
code { font-family: 'DejaVu Sans Mono', monospace; font-size: 8.8pt; background: #eef2f7;
       padding: 0.2mm 1.2mm; border-radius: 1mm; color: #0b3b6e; }
pre { background: #0e1622; color: #d7e3f2; border-radius: 2mm; padding: 3mm 3.5mm;
      font-size: 8.4pt; line-height: 1.45; overflow-wrap: anywhere; white-space: pre-wrap;
      page-break-inside: avoid; }
pre code { background: none; color: inherit; padding: 0; }
blockquote { background: #fdf3e3; border-left: 4px solid #e8a33d; margin: 3mm 0;
             padding: 2.5mm 3.5mm; border-radius: 1mm; }
blockquote p { margin: 0; }
img { width: 100%; height: auto; display: block; margin: 2mm 0 3mm;
      border: 1px solid #d5dde7; border-radius: 2mm; }
hr { border: none; border-top: 1px solid #d5dde7; margin: 5mm 0; }
strong { color: #0b3b6e; }
"""

def main():
    md_text = SRC.read_text(encoding="utf-8")
    body = markdown.markdown(md_text, extensions=["tables", "fenced_code", "sane_lists"])
    html = ("<!DOCTYPE html><html lang='zh-CN'><head><meta charset='utf-8'>"
            f"<style>{CSS}</style></head><body>{body}</body></html>")
    HTML(string=html, base_url=str(HERE)).write_pdf(str(OUT))
    print("wrote", OUT, OUT.stat().st_size, "bytes")

if __name__ == "__main__":
    main()
