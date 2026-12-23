"""OCR for scanned PDF pages. Runs locally; the models ship inside the rapidocr package."""
import pypdfium2 as pdfium

SCALE = 2.5  # 180 dpi

_engine = None


def page_count(data):
    doc = pdfium.PdfDocument(data)
    try:
        return len(doc)
    finally:
        doc.close()


def read(data, page):
    """[(x0, x1, y centre, text)] for one page, in PDF points from the top left."""
    global _engine
    if _engine is None:
        from rapidocr import RapidOCR  # slow import, only needed for scans
        _engine = RapidOCR(params={"Global.log_level": "critical"})
    doc = pdfium.PdfDocument(data)
    try:
        image = doc[page].render(scale=SCALE).to_numpy()
    finally:
        doc.close()
    result = _engine(image)
    if not result.txts:
        return []
    out = []
    for box, text in zip(result.boxes, result.txts):
        xs, ys = [p[0] for p in box], [p[1] for p in box]
        out.append((float(min(xs)) / SCALE, float(max(xs)) / SCALE, float(sum(ys)) / 4 / SCALE, text))
    return out
