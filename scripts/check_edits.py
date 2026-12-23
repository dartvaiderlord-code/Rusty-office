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
from openpyxl.formatting.rule import CellIsRule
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


def check_review(binary, root, source):
    draft, accepted = root / "Примечание.docx", root / "После проверки.docx"
    paragraph = "Итого 📦 <А & Б>"
    note = {"op": "patch_comment", "paragraph": 0, "from": paragraph,
            "start": 6, "end": 7, "id": 15, "text": "Проверить & сверить", "author": "Борис"}
    request(binary, source, {"op": "word", "edits": [note]}, draft)
    check_parts(source, draft, {"word/document.xml", "word/comments.xml"},
                ("word/media/", "word/embeddings/", "word/comments.xml", "word/header"))
    edited = docx.Document(draft)
    assert edited.paragraphs[0].text == paragraph
    assert edited.comments.get(15).text == note["text"]
    assert edited.comments.get(15).author == note["author"]
    assert len(edited.comments) == 2
    p = edited.paragraphs[0]._p
    assert len(p.xpath('./w:commentRangeStart[@w:id="15"]')) == 1
    assert len(p.xpath('./w:commentRangeEnd[@w:id="15"]')) == 1
    assert len(p.xpath('./w:r/w:commentReference[@w:id="15"]')) == 1
    assert p.xpath('./w:commentRangeStart[@w:id="15"]/following-sibling::w:r[1]/w:t/text()') == ["📦"]
    deletion = {**note, "text": None, "expected_text": note["text"]}
    del deletion["author"]
    request(binary, draft, {"op": "word", "edits": [{**deletion, "expected_text": "changed"}]},
            accepted, reject=True)
    request(binary, draft, {"op": "word", "edits": [deletion]}, accepted)
    check_parts(draft, accepted, {"word/document.xml", "word/comments.xml"}, ("word/embeddings/",))
    after = docx.Document(accepted)
    assert after.paragraphs[0].text == paragraph and after.paragraphs[0].runs[0].bold
    assert [comment.text for comment in after.comments] == ["Сверить накладную"]
    assert not after.paragraphs[0]._p.xpath('.//w:commentReference')
    print("DOCX added and removed a comment on an emoji, preserved existing comment and parts OK")


def check_sort(binary, root):
    source, output = root / "Строки.xlsx", root / "Сортировка.xlsx"
    book = openpyxl.Workbook()
    tab = book.active
    tab.title = "Sales"
    tab.append(["Order", "Units", "Rate", "Total"])
    items = [("Иван", 42, 3), ("Мария", 8, 2), ("Юлия", 8, 12), ("Лев", 5, 15)]
    for row, (name, count, rate) in enumerate(items, 2):
        tab.append([name, count, rate])
        tab.cell(row, 2).number_format = "00000"
        tab.cell(row, 1).font = Font(name="Arial", bold=name == "Юлия")
        tab.cell(row, 6, f"Fixed {row}")
    book.save(source)
    raw = source.read_bytes()
    formula = {"op": "excel", "edits": [
        {"sheet": "Sales", "at": "D2",
         "values": [[{"formula": f"=$B{r}*C{r}"}] for r in range(2, 6)]},
        {"sheet": "Sales", "at": "F6", "values": [[{"formula": "=D2+D3"}]]}
    ]}
    original = root / "Суммы.xlsx"
    request(binary, source, formula, original)
    sort = {"op": "sort_range", "sheet": "Sales", "range": "A1:D5",
            "column": 2, "descending": False, "header": True}
    request(binary, original, {**sort, "revision": 99}, output, reject=True)
    request(binary, original, sort, output)
    tab = openpyxl.load_workbook(output).active
    totals = openpyxl.load_workbook(output, data_only=True).active
    assert tab["A1"].value == "Order" and source.read_bytes() == raw
    for row, (name, count, rate) in enumerate(sorted(items, key=lambda x: x[1]), 2):
        assert tab.cell(row, 1).value == name, (row, tab.cell(row, 1).value)
        assert bool(tab.cell(row, 1).font.bold) == (name == "Юлия")
        assert tab.cell(row, 2).number_format == "00000" and tab.cell(row, 2).value == count
        assert tab.cell(row, 4).value == f"=$B{row}*C{row}"
        assert tab.cell(row, 6).value == f"Fixed {row}"
        assert totals.cell(row, 4).value == count * rate, (row, totals.cell(row, 4).value)
    assert totals["F6"].value == 91, totals["F6"].value
    print("XLSX stable sort, cell styles, relative references, totals and adjacent cells OK")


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
    check_review(binary, root, output)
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
    styled = root / "оформление.docx"
    request(binary, inserted, {"op": "word", "edits": [
        {"op": "patch_format", "paragraph": 0, "from": text["text"],
         "spans": [{"start": 6, "end": 7, "font": {"underline": True, "color": "116B54"}}],
         "format": {"after_pt": 8, "keep_next": True}},
        {"op": "patch_cell_format", "table": 0, "row": 1, "column": 0,
         "from": cell["text"], "spans": [{"start": 1, "end": 2, "font": {"bold": True}}]}
    ]}, styled)
    check_parts(inserted, styled, {"word/document.xml"}, ("word/media/", "word/embeddings/", "word/comments.xml"))
    d = docx.Document(styled)
    assert d.paragraphs[0].text == text["text"]
    assert d.paragraphs[0].paragraph_format.space_after.pt == 8
    emoji = next(r for r in d.paragraphs[0].runs if r.text == '📦')
    assert emoji.underline and emoji.italic and str(emoji.font.color.rgb) == '116B54'
    label = d.tables[0].cell(1, 0).paragraphs[0]
    assert label.text == cell["text"]
    assert any(r.text == 'A' and r.bold and r.underline for r in label.runs)
    assert len(d.inline_shapes) == 2 and len(d.comments) == 1
    print("DOCX: partial run style, cell, pictures, embedded XLSX, comments, header and stale edit OK")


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


def check_filter(binary, root):
    source, filtered, cleared = (root / name for name in ("rows.xlsx", "visible.xlsx", "cleared.xlsx"))
    book = openpyxl.Workbook()
    tab = book.active
    tab.title = "Sales"
    for row in [["Region", "Orders"], ["Юг", 1], ["Север", 5], ["Юг", 3], ["Юг", 10]]:
        tab.append(row)
    tab.row_dimensions[5].hidden = True
    tab.conditional_formatting.add("B2:B5", CellIsRule(operator="greaterThan", formula=["2"],
                                   font=Font(bold=True, color="EE1166")))
    book.save(source)
    criteria = [{"column": 1, "values": ["Юг"]}]
    def operation(area, conditions):
        return {"op": "change_layout", "sheet": "Sales", "changes": [
            {"action": "auto_filter", "range": area, "filters": conditions}
        ]}
    request(binary, source, operation("A1:B5", criteria), filtered)
    tab = openpyxl.load_workbook(filtered).active
    assert tab.auto_filter.ref == "A1:B5"
    assert tab.auto_filter.filterColumn[0].filters.filter == ["Юг"]
    assert tab.row_dimensions[3].hidden and tab.row_dimensions[5].hidden
    assert not tab.row_dimensions[2].hidden and not tab.row_dimensions[4].hidden
    request(binary, filtered, operation(None, []), cleared)
    tab = openpyxl.load_workbook(cleared).active
    assert tab.auto_filter.ref is None
    assert not tab.row_dimensions[3].hidden and tab.row_dimensions[5].hidden
    assert tab.conditional_formatting["B2:B5"][0].dxf.font.bold
    assert list(tab.values) == list(book.active.values)
    for lock in (False, True):
        book.security.lockStructure = lock
        locked = root / f"lock-{lock}.xlsx"
        book.save(locked)
        request(binary, locked, operation("A1:B5", criteria), root / f"result-{lock}.xlsx", reject=lock)
        request(binary, locked, {"op":"add_sheet", "name":"New"}, root / f"add-{lock}.xlsx", reject=lock)
        request(binary, locked, {"op":"rename_sheet", "sheet":"Sales", "name":"July"},
                root / f"rename-{lock}.xlsx", reject=lock)
    print("XLSX filter values, manual visibility, structure protection and conditional style OK")


def check_sizes(binary, root):
    book = openpyxl.Workbook()
    tab = book.active
    tab["C6"] = "Заказы"
    tab["C8"] = "=1+2"
    tab.column_dimensions.group("B", "G", outline_level=2, hidden=True)
    tab.row_dimensions[6].hidden = True
    source, output = root / "sizes.xlsx", root / "resized.xlsx"
    book.save(source)
    request(binary, source, {"op": "change_layout", "sheet": tab.title, "changes": [
        {"action": "column_width", "column": 3, "width": 17.25},
        {"action": "column_width", "column": 8, "width": 42},
        {"action": "column_width", "column": 5, "width": 22.5},
        {"action": "row_height", "row": 7, "points": 17.25},
        {"action": "row_height", "row": 6, "points": 23},
    ]}, output)
    check_parts(source, output, {"xl/worksheets/sheet1.xml"}, [])
    saved = openpyxl.load_workbook(output).active
    assert saved.calculate_dimension() == "C6:C8"
    assert saved["C6"].value == "Заказы" and saved["C8"].value == "=1+2"
    assert saved.row_dimensions[6].hidden and saved.row_dimensions[6].height == 23
    assert saved.row_dimensions[7].height == 17.25
    assert [saved.column_dimensions[c].width for c in "CEH"] == [17.25, 22.5, 42]
    for column in "BCDEF":
        span = saved.column_dimensions[column]
        assert span.hidden and span.outlineLevel == 2
    assert saved.column_dimensions["F"].max == 7
    assert not saved.column_dimensions["H"].hidden
    print("XLSX sparse row heights, grouped widths, hidden spans and unrelated parts OK")


def check_fill_handle(binary, root):
    """Reopen real XLSX packages after dragging through a partial source block."""
    source, up, left, copied = (root / f"fill-{s}.xlsx" for s in ("input", "up", "left", "copy"))
    book = openpyxl.Workbook()
    sheet = book.active
    sheet.title = "Ряды"
    sheet["A1"] = 2
    for r, value in ((5, 10), (6, 12)):
        sheet[f"B{r}"] = value
        sheet[f"C{r}"] = f"=B{r}*$A$1"
    sheet["B6"].font = Font(bold=True)
    sheet["E8"], sheet["F8"] = 10, 12
    sheet["E9"], sheet["F9"] = "=E8+$A$1", "=F8+$A$1"
    sheet["E10"], sheet["F10"] = "день", "ночь"
    sheet["F10"].fill = PatternFill("solid", fgColor="FF174860")
    book.save(source)

    def drag(src, dest, origin, at, height, width, rows, columns, direction, copy=False):
        clip = request(binary, src, {"op": "copy_range", "sheet": sheet.title, "at": origin,
                                     "rows": height, "columns": width})
        clip["fill"] = {"rows": rows, "columns": columns, "direction": direction, "copy": copy}
        request(binary, src, {"op": "paste_range", "sheet": sheet.title, "at": at,
                              "mode": "all", "content": clip}, dest)

    drag(source, up, "B5", "B2", 2, 2, 3, 2, "up")
    drag(up, left, "E8", "B8", 3, 2, 3, 3, "left")
    saved = openpyxl.load_workbook(left).active
    values = openpyxl.load_workbook(left, data_only=True).active
    assert saved["A1"].value == 2
    for row, col, amount, text in zip(range(2, 7), "BCDEF", (4, 6, 8, 10, 12),
                                       ("ночь", "день", "ночь", "день", "ночь")):
        assert saved[f"B{row}"].value == saved[f"{col}8"].value == amount
        assert bool(saved[f"B{row}"].font.bold) == (row % 2 == 0)
        assert saved[f"C{row}"].value == Translator("=B5*$A$1", origin="C5").translate_formula(f"C{row}")
        assert values[f"C{row}"].value == amount * 2
        assert saved[f"{col}9"].value == f"={col}8+$A$1"
        assert values[f"{col}9"].value == amount + 2
        assert saved[f"{col}10"].value == text
        assert (saved[f"{col}10"].fill.fgColor.rgb == "FF174860") == (text == "ночь")
    drag(source, copied, "E8", "B8", 3, 2, 3, 3, "left", copy=True)
    saved = openpyxl.load_workbook(copied).active
    assert [c.value for c in saved["B8:F8"][0]] == [12, 10, 12, 10, 12]
    print("Green fill up and left, partial blocks, numeric series, Ctrl, styles and formula caches OK")


def check_sheet_drawing(binary, root):
    source, styled, output = (root / f"{n}.xlsx" for n in ("drawing", "styled", "placed"))
    make_book(source)
    request(binary, source, {"op": "change_layout", "sheet": "Input", "changes": [
        {"action": "table_style", "range": "A1:D3", "header": True, "bands": True,
         "accent": "116655", "stripe": "DCEEDD"}
    ]}, styled)
    check_parts(source, styled, {"xl/styles.xml", "xl/worksheets/sheet1.xml"}, ["xl/charts/"])
    sheet = openpyxl.load_workbook(styled)["Input"]
    assert sheet["A1"].fill.fgColor.rgb == "FF116655" and sheet["A1"].font.bold
    assert sheet["B2"].value == DATE and sheet["B2"].number_format == DATE_CODE
    assert sheet["C2"].value == 2.5 and sheet["C2"].number_format == NUMBER_CODE
    assert sheet["D2"].value == FORMULA and sheet["D2"].number_format == "0.00"
    assert sheet["D2"].fill.fgColor.rgb == "FFDCEEDD" and sheet["D2"].font.bold
    framed = root / "borders.xlsx"
    request(binary, styled, {"op": "change_layout", "sheet": "Input", "changes": [
        {"action": "borders", "range": "A1:D3", "inside_h": {"style": "dashed"},
         "inside_v": {"style": "mediumDashed"}, "top": {"style": "double", "color": "0D5056"}},
        {"action": "borders", "range": "B2", "left": {"style": "none"},
         "diagonal_down": {"style": "dashDot", "color": "983C88"}},
        {"action": "patch_style", "range": "A1:D3", "format": {"italic": True, "wrap": True}},
    ]}, framed)
    check_parts(styled, framed, {"xl/styles.xml", "xl/worksheets/sheet1.xml"}, ["xl/charts/"])
    after = openpyxl.load_workbook(framed)["Input"]
    assert after["A1"].border.top.style == "double" and after["A1"].border.top.color.rgb == "FF0D5056"
    assert after["B2"].border.diagonalDown and after["B2"].border.diagonal.style == "dashDot"
    assert after["B2"].border.left.style is None and after["A2"].border.right.style is None
    assert after["B2"].border.right.style == after["C2"].border.left.style == "mediumDashed"
    assert after["B2"].border.bottom.style == after["B3"].border.top.style == "dashed"
    for address in ("A1", "B2", "C2", "D2"):
        old, new = sheet[address], after[address]
        assert new.number_format == old.number_format and new.value == old.value
        assert new.font.bold == old.font.bold and new.font.italic and new.alignment.wrap_text
        assert new.fill.fgColor.rgb == old.fill.fgColor.rgb
    print("Excel outer, shared and diagonal borders, mixed formats, date and formula preservation OK")
    png = "iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAQAAAC1HAwCAAAAC0lEQVR42mNk+A8AAQUBAScY42YAAAAASUVORK5CYII="
    request(binary, styled, {"op": "edit_sheet_picture", "sheet": "Unit Price", "picture": {
        "action": "insert", "at": "C7", "width_px": 84, "height_px": 64, "png": png
    }}, output)
    image, = request(binary, output, {"op": "sheet_pictures", "sheet": "Unit Price"})
    assert image["at"] == "C7" and image["width_px"] == 84 and image["height_px"] == 64
    with ZipFile(styled) as before, ZipFile(output) as after:
        assert after.read(image["part"]) == base64.b64decode(png)
        for key in before.namelist():
            if key.startswith(("xl/charts/", "xl/worksheets/")):
                assert after.read(key) == before.read(key), key
    assert len(openpyxl.load_workbook(output)["Unit Price"]._charts) == 1
    print("XLSX pictures alongside charts, table headers, date, decimal and formula styles OK")


if __name__ == "__main__":
    executable = Path(sys.argv[1]).absolute()
    with tempfile.TemporaryDirectory() as temp:
        folder = Path(temp)
        check_word(executable, folder, check_excel(executable, folder))
        check_filter(executable, folder)
        check_sort(executable, folder)
        check_sizes(executable, folder)
        check_fill_handle(executable, folder)
        check_sheet_drawing(executable, folder)
