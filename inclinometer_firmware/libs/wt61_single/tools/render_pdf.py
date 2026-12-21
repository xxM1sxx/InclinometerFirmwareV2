from __future__ import annotations

import html
import re
from pathlib import Path

from reportlab.lib import colors
from reportlab.lib.enums import TA_LEFT
from reportlab.lib.pagesizes import A4
from reportlab.lib.styles import ParagraphStyle, getSampleStyleSheet
from reportlab.lib.units import mm
from reportlab.platypus import (
    PageBreak,
    Paragraph,
    Preformatted,
    SimpleDocTemplate,
    Spacer,
    Table,
    TableStyle,
)


ROOT = Path(__file__).resolve().parents[1]
DOCS = ROOT / "docs"
README = ROOT / "README.md"
API = DOCS / "API.md"
PDF_PATH = DOCS / "WT61_Single_Library_Documentation.pdf"


def clean_inline(text: str) -> str:
    text = html.escape(text)
    text = re.sub(r"`([^`]+)`", r"<font name='Courier'>\1</font>", text)
    text = re.sub(r"\*\*([^*]+)\*\*", r"<b>\1</b>", text)
    text = re.sub(r"\[([^\]]+)\]\([^)]+\)", r"\1", text)
    return text


def build_styles():
    styles = getSampleStyleSheet()
    styles.add(
        ParagraphStyle(
            name="DocTitle",
            parent=styles["Title"],
            fontName="Helvetica-Bold",
            fontSize=22,
            leading=27,
            textColor=colors.HexColor("#10243a"),
            spaceAfter=12,
            alignment=TA_LEFT,
        )
    )
    styles.add(
        ParagraphStyle(
            name="DocH2",
            parent=styles["Heading2"],
            fontName="Helvetica-Bold",
            fontSize=14,
            leading=18,
            textColor=colors.HexColor("#10243a"),
            spaceBefore=10,
            spaceAfter=5,
        )
    )
    styles.add(
        ParagraphStyle(
            name="DocH3",
            parent=styles["Heading3"],
            fontName="Helvetica-Bold",
            fontSize=11.2,
            leading=14,
            textColor=colors.HexColor("#10243a"),
            spaceBefore=7,
            spaceAfter=4,
        )
    )
    styles.add(
        ParagraphStyle(
            name="DocBody",
            parent=styles["BodyText"],
            fontName="Helvetica",
            fontSize=9.6,
            leading=13.2,
            spaceAfter=5,
        )
    )
    styles.add(
        ParagraphStyle(
            name="DocList",
            parent=styles["BodyText"],
            fontName="Helvetica",
            fontSize=9.5,
            leading=12.8,
            leftIndent=12,
            firstLineIndent=-8,
            spaceAfter=3,
        )
    )
    styles.add(
        ParagraphStyle(
            name="DocCode",
            fontName="Courier",
            fontSize=7.4,
            leading=9.2,
            backColor=colors.HexColor("#eef3f8"),
            borderPadding=5,
            spaceBefore=4,
            spaceAfter=6,
        )
    )
    return styles


def append_markdown(story, markdown: str, styles) -> None:
    code_lines: list[str] = []
    table_lines: list[str] = []
    in_code = False

    def flush_code() -> None:
        nonlocal code_lines
        if code_lines:
            story.append(Preformatted("\n".join(code_lines), styles["DocCode"]))
            code_lines = []

    def flush_table() -> None:
        nonlocal table_lines
        if not table_lines:
            return

        rows = []
        for line in table_lines:
            if re.match(r"^\|\s*-", line):
                continue
            cells = [clean_inline(cell.strip()) for cell in line.strip("|").split("|")]
            rows.append([Paragraph(cell, styles["DocBody"]) for cell in cells])

        if rows:
            table = Table(rows, repeatRows=1)
            table.setStyle(
                TableStyle(
                    [
                        ("GRID", (0, 0), (-1, -1), 0.4, colors.HexColor("#cdd7e1")),
                        ("BACKGROUND", (0, 0), (-1, 0), colors.HexColor("#e8f1f8")),
                        ("VALIGN", (0, 0), (-1, -1), "TOP"),
                        ("LEFTPADDING", (0, 0), (-1, -1), 5),
                        ("RIGHTPADDING", (0, 0), (-1, -1), 5),
                        ("TOPPADDING", (0, 0), (-1, -1), 4),
                        ("BOTTOMPADDING", (0, 0), (-1, -1), 4),
                    ]
                )
            )
            story.append(table)
            story.append(Spacer(1, 5))

        table_lines = []

    for raw in markdown.splitlines():
        line = raw.rstrip()

        if line.startswith("```"):
            if in_code:
                flush_code()
            else:
                flush_table()
            in_code = not in_code
            continue

        if in_code:
            code_lines.append(line)
            continue

        if line.startswith("|"):
            table_lines.append(line)
            continue

        flush_table()

        if not line.strip():
            continue

        if line.startswith("# "):
            story.append(Paragraph(clean_inline(line[2:]), styles["DocTitle"]))
            continue

        if line.startswith("## "):
            story.append(Paragraph(clean_inline(line[3:]), styles["DocH2"]))
            continue

        if line.startswith("### "):
            story.append(Paragraph(clean_inline(line[4:]), styles["DocH3"]))
            continue

        numbered = re.match(r"^(\d+)\.\s+(.*)$", line)
        if numbered:
            story.append(Paragraph(f"{numbered.group(1)}. {clean_inline(numbered.group(2))}", styles["DocList"]))
            continue

        if line.startswith("- "):
            story.append(Paragraph(f"- {clean_inline(line[2:])}", styles["DocList"]))
            continue

        story.append(Paragraph(clean_inline(line), styles["DocBody"]))

    flush_code()
    flush_table()


def footer(canvas, doc):
    canvas.saveState()
    canvas.setFont("Helvetica", 8)
    canvas.setFillColor(colors.HexColor("#64748b"))
    canvas.drawString(15 * mm, 9 * mm, "WT61 Single Library Documentation")
    canvas.drawRightString(A4[0] - 15 * mm, 9 * mm, f"Halaman {doc.page}")
    canvas.restoreState()


def main() -> None:
    styles = build_styles()
    story = []

    append_markdown(story, README.read_text(encoding="utf-8"), styles)
    story.append(PageBreak())
    append_markdown(story, API.read_text(encoding="utf-8"), styles)

    doc = SimpleDocTemplate(
        str(PDF_PATH),
        pagesize=A4,
        rightMargin=15 * mm,
        leftMargin=15 * mm,
        topMargin=15 * mm,
        bottomMargin=16 * mm,
        title="WT61 Single Library Documentation",
        author="Codex",
    )
    doc.build(story, onFirstPage=footer, onLaterPages=footer)
    print(PDF_PATH)


if __name__ == "__main__":
    main()
