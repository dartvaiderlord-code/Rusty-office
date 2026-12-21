"""Verify edited OOXML with python-docx and openpyxl, including cached values."""
import base64
from datetime import datetime
from io import BytesIO
import json
from pathlib import Path
import subprocess
import sys
import tempfile
from zipfile import ZipFile

import docx
from docx.opc.constants import RELATIONSHIP_TYPE as RT
from docx.opc.packuri import PackURI
from docx.opc.part import Part
from docx.shared import Pt
import openpyxl
from openpyxl.chart import BarChart, Reference
from openpyxl.formula.translate import Translator
from openpyxl.styles import Font, PatternFill


def request(binary, source, body, output=None, *, reject=False):
    args = ["edit", source, output] if output else ["query", source]
    result = subprocess.run(
        [binary, *args, "-"], input=json.dumps(body).encode(), capture_output=True, timeout=90
    )
    if reject:
        assert result.returncode == 1 and not output.exists(), result
        return
    assert result.returncode == 0, (source.name, result.stderr.decode(errors="replace"))
    return json.loads(result.stdout)["result"]


def check_parts(source, output, changed, required):
    with ZipFile(source) as before, ZipFile(output) as after:
        assert after.testzip() is None
        names = set(before.namelist())
        assert names == set(after.namelist())
        for prefix in required:
            assert any(n.startswith(prefix) for n in names), prefix
        for name in names - changed:
            assert before.read(name) == after.read(name), name


def make_document(path, workbook):
    doc = docx.Document()
    title = doc.add_paragraph()
    title.paragraph_format.keep_with_next = True
    title.add_run("Цена ").bold = True
    title.add_run("товара").italic = True
    table = doc.add_table(rows=2, cols=2, style="Table Grid")
    table.cell(0, 0).text = "Артикул"
    table.cell(1, 0).paragraphs[0].add_run("ABC").underline = True
    note = doc.add_paragraph("Проверить при поставке")
    doc.add_comment(note.runs[0], text="Сверить накладную", author="Анна")
    doc.sections[0].header.paragraphs[0].text = "Отдел снабжения"
    # A tiny PNG and a related workbook exercise both kinds of binary payload.
    pixel = base64.b64decode(
        "iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAQAAAC1HAwCAAAAC0lEQVR42mNk"
        "+A8AAQUBAScY42YAAAAASUVORK5CYII="
    )
    doc.add_picture(BytesIO(pixel), width=Pt(12))
    embedded = Part(
        PackURI("/word/embeddings/orders.xlsx"),
        "application/vnd.openxmlformats-officedocument.spreadsheetml.sheet",
        workbook.read_bytes(), doc.part.package,
    )
    doc.part.relate_to(embedded, RT.PACKAGE)
    doc.save(path)


def check_word(binary, root, workbook):
    source, output = root / "письмо.docx", root / "копия.docx"
    make_document(source, workbook)
    original = source.read_bytes()
    text = {
        "op": "patch_text", "paragraph": 0, "from": "Цена товара", "text": "Итого 📦 <А & Б>",
        "fragments": [["Цена ", "Итого "], ["товара", "📦 <А & Б>"]],
    }
    cell = {"op": "patch_cell", "table": 0, "row": 1, "column": 0,
            "from": "ABC", "text": " A & B "}
    stale = {"op": "word", "edits": [text, {**cell, "from": "old"}]}
    request(binary, source, stale, output, reject=True)
    request(binary, source, {"op": "word", "edits": [text, cell]}, output)
    assert source.read_bytes() == original
    check_parts(source, output, {"word/document.xml"},
                ("word/media/", "word/embeddings/", "word/comments.xml", "word/header"))
    edited = docx.Document(output)
    paragraph = edited.paragraphs[0]
    assert paragraph.text == text["text"] and paragraph.paragraph_format.keep_with_next
    assert paragraph.runs[0].bold and paragraph.runs[0].text == "Итого "
    assert paragraph.runs[1].italic and paragraph.runs[1].text == "📦 <А & Б>"
    changed = edited.tables[0].cell(1, 0)
    assert changed.text == cell["text"] and changed.paragraphs[0].runs[0].underline
    assert edited.tables[0].cell(0, 0).text == "Артикул"
    assert edited.sections[0].header.paragraphs[0].text == "Отдел снабжения"
    assert len(edited.inline_shapes) == 1
    assert [comment.text for comment in edited.comments] == ["Сверить накладную"]
    # Insert another inline image between two styled runs. Preserve the
    # existing drawing, comments, header, and the embedded workbook.
    inserted = root / "иллюстрация.docx"
    png = "iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAQAAAC1HAwCAAAAC0lEQVR42mNk+A8AAQUBAScY42YAAAAASUVORK5CYII="
    request(binary, output, {"op": "insert_pictures", "pictures": [{
        "paragraph": 0, "run": 1, "png": png, "width_px": 72, "height_px": 48
    }]}, inserted)
    d = docx.Document(inserted)
    assert len(d.inline_shapes) == 2
    assert (d.inline_shapes[0].width, d.inline_shapes[0].height) == (72 * 9525, 48 * 9525)
    assert d.paragraphs[0].text == paragraph.text
    runs = d.paragraphs[0].runs
    assert runs[0].bold and runs[2].italic and runs[1]._r.xpath(".//w:drawing")
    assert [comment.text for comment in d.comments] == ["Сверить накладную"]
    with ZipFile(inserted) as z:
        assert z.read("word/embeddings/orders.xlsx") == workbook.read_bytes()
    print("DOCX inline picture position, extent and original parts OK")
    print("DOCX: runs, table cell, picture, embedded XLSX, comments, header and stale edit OK")


DATE = datetime(2024, 2, 29)
DATE_CODE = "dd.mm.yyyy"
NUMBER_CODE = "#,##0.0000"
FORMULA = "=C2*$A2+C$1+$A$1+'Unit Price'!C2"


def make_book(path):
    book = openpyxl.Workbook()
    source = book.active
    source.title = "Input"
    report = book.create_sheet("Report")
    prices = book.create_sheet("Unit Price")
    source["A1"], source["A2"], source["C1"] = 4, 2, 3
    source["B2"], source["C2"], source["D2"] = DATE, 2.5, FORMULA
    source["B2"].number_format = DATE_CODE
    source["C2"].number_format = NUMBER_CODE
    source["D2"].font = Font(bold=True, color="FF234567")
    source["D2"].fill = PatternFill("solid", fgColor="FFFFEECC")
    source["D2"].number_format = "0.00"
    report["A1"], report["D1"], report["G1"] = 7, 9, 10
    report["A4"], report["A5"], report["A8"] = 4, 6, 3
    report["J1"] = "=SUM(E4:E5,H4:H5)"
    report["D8"], report["E8"] = 12, 0
    report["E8"].number_format = "0.000"
    report.freeze_panes = "B2"
    prices["C2"] = 11
    prices["D4"], prices["D5"], prices["D8"] = 6, 8, 8
    prices["G4"], prices["G5"] = 20, 21
    chart = BarChart()
    chart.add_data(Reference(prices, min_col=4, min_row=4, max_row=5))
    prices.add_chart(chart, "K2")
    book.save(path)


def check_other_book(binary, root, block):
    # This file's custom style IDs refer to different codes. Numeric IDs alone
    # cannot reproduce the source dates and decimal precision.
    target, output = root / "другая.xlsx", root / "перенос.xlsx"
    book = openpyxl.Workbook()
    report = book.active
    report.title = "Report"
    report["A1"], report["A4"], report["D1"] = 7, 4, 9
    report["A1"].number_format = '0.00 "шт."'
    book.create_sheet("Unit Price")["D4"] = 6
    book.save(target)
    paste = {"op": "paste_range", "sheet": "Report", "at": "C4", "mode": "all"}
    request(binary, target, {**paste, "content": block}, output)
    saved = openpyxl.load_workbook(output)["Report"]
    assert saved["A1"].number_format == report["A1"].number_format
    assert saved["C4"].value == DATE and saved["C4"].number_format == DATE_CODE
    assert saved["D4"].value == 2.5 and saved["D4"].number_format == NUMBER_CODE
    assert saved["E4"].value == Translator(FORMULA, origin="D2").translate_formula("E4")
    assert openpyxl.load_workbook(output, data_only=True)["Report"]["E4"].value == 32


def check_excel(binary, root):
    source = root / "данные.xlsx"
    filled, output = root / "заполнение.xlsx", root / "отчёт.xlsx"
    make_book(source)
    original = source.read_bytes()
    copy = {"op": "copy_range", "sheet": "Input", "rows": 1}
    paste = {"op": "paste_range", "sheet": "Report"}
    block = request(binary, source, {**copy, "at": "B2", "columns": 3})
    check_other_book(binary, root, block)
    block["fill"] = {"rows": 2, "columns": 6}
    request(binary, source, {**paste, "at": "C4", "mode": "all", "content": block}, filled)
    single = request(binary, filled, {**copy, "at": "D2", "columns": 1})
    request(binary, filled, {**paste, "at": "E8", "mode": "formulas", "content": single}, output)
    assert source.read_bytes() == original
    check_parts(source, output, {"xl/worksheets/sheet1.xml", "xl/worksheets/sheet2.xml"},
                ("xl/charts/", "xl/drawings/", "xl/styles.xml"))
    book = openpyxl.load_workbook(output)
    cache = openpyxl.load_workbook(output, data_only=True)
    assert book["Input"]["D2"].value == FORMULA
    assert cache["Input"]["D2"].value == 23
    sheet, values = book["Report"], cache["Report"]
    assert sheet.freeze_panes == "B2"
    for row in (4, 5):
        for start in (3, 6):
            date = sheet.cell(row, start)
            number = sheet.cell(row, start + 1)
            total = sheet.cell(row, start + 2)
            assert date.value == DATE and date.number_format == DATE_CODE, date.coordinate
            assert number.value == 2.5 and number.number_format == NUMBER_CODE, number.coordinate
            assert total.font.bold and total.fill.fgColor.rgb == "FFFFEECC"
            assert total.number_format == "0.00"
    assert sheet["E8"].number_format == "0.000"
    translator = Translator(FORMULA, origin="D2")
    expected = {"E4": 32, "E5": 39, "H4": 47, "H5": 53, "E8": 60}
    for ref, amount in expected.items():
        assert sheet[ref].value == translator.translate_formula(ref), (ref, sheet[ref].value)
        assert values[ref].value == amount, (ref, values[ref].value)
    assert values["J1"].value == 171, values["J1"].value
    print("XLSX: mixed references, two-dimensional fill, dates, styles, chart and caches OK")
    return output


if __name__ == "__main__":
    executable = Path(sys.argv[1]).absolute()
    with tempfile.TemporaryDirectory() as temp:
        folder = Path(temp)
        check_word(executable, folder, check_excel(executable, folder))
