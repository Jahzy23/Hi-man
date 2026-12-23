"""Characters with positions from a PDF, grouped into visual lines."""
import threading

import pypdfium2 as pdfium

_lock = threading.Lock()  # PDFium is not thread-safe


def pages(data, tolerance=4.0):
    """List of pages; each page is a list of (y, [(x0, x1, text), ...]) lines, top to bottom."""
    with _lock:
        doc = pdfium.PdfDocument(data)
        try:
            return [_lines(doc[i], tolerance) for i in range(len(doc))]
        finally:
            doc.close()


def _lines(page, tolerance):
    text, height = page.get_textpage(), page.get_height()
    runs = []
    # Per character: PDFium's own runs overlap at ligatures and repeat letters.
    for i, char in enumerate(text.get_text_range(errors="replace") if text.count_chars() else ""):
        if i >= text.count_chars() or not char.isprintable() or char.isspace():
            continue
        left, bottom, right, _ = text.get_charbox(i, loose=True)
        runs.append((height - bottom, left, right, char))
    runs.sort()
    lines = []
    for y, x0, x1, s in runs:
        if lines and y - lines[-1][0] <= tolerance:
            lines[-1][1].append((x0, x1, s))
        else:
            lines.append((y, [(x0, x1, s)]))
    return [(y, sorted(parts)) for y, parts in lines]


def join(parts, lo=float("-inf"), hi=float("inf")):
    """Text of the characters starting in [lo, hi), with spaces where there is a visible gap."""
    out, end = "", None
    for x0, x1, s in parts:
        if lo <= x0 < hi:
            if end is not None and x0 - end > 1.2:
                out += " "
            out += s
            end = x1
    return " ".join(out.split())
