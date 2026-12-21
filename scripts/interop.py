"""Cross-check Rusty-office with independent DOCX and XLSX implementations."""
import json
from pathlib import Path
import subprocess
import sys
import tempfile
from zipfile import ZipFile
from xml.etree import ElementTree as ET

import docx
import openpyxl
from openpyxl.chart import BarChart, Reference
from openpyxl.styles import Font
from openpyxl.formatting.rule import ColorScaleRule
from openpyxl.worksheet.datavalidation import DataValidation

BIN = Path(sys.argv[1]).absolute()


def cli(*args, request=None):
    command = [BIN, *args]
    if request is not None:
        command.append("-")
    return subprocess.run(command, input=json.dumps(request).encode(), check=True,
                          stdout=subprocess.PIPE).stdout


def parts(path):
    with ZipFile(path) as archive:
        assert archive.testzip() is None
        return {name: archive.read(name) for name in archive.namelist()}


def word(root):
    source, output = root / "шаблон.docx", root / "письмо.docx"
    doc = docx.Document()
    doc.add_heading("Предложение", level=1)
    p = doc.add_paragraph()
    p.add_run("Цена ").bold = True
    p.add_run("товара").italic = True
    doc.add_table(rows=2, cols=2).cell(1, 0).text = "Таблица"
    doc.sections[0].header.paragraphs[0].text = "Компания"
    doc.save(source)
    cli("edit", source, output, request={"op": "word", "edits": [
        {"op": "replace", "find": "товара", "with": "доставки"},
        {"op": "paragraph", "text": "Итого", "font": {"bold": True}},
    ]})
    updated = docx.Document(output)
    assert updated.paragraphs[1].text == "Цена доставки"
    assert updated.paragraphs[1].runs[0].bold
    assert updated.paragraphs[1].runs[-1].italic
    assert updated.paragraphs[-1].runs[0].bold
    assert updated.tables[0].cell(1, 0).text == "Таблица"
    assert updated.sections[0].header.paragraphs[0].text == "Компания"
    assert cli("export", output, request={"format": "pdf"}).startswith(b"%PDF-")
    print("python-docx round-trip OK")


def word_spacing(root):
    # Equivalent specifications must give the same visible result. Preserve
    # the original package as well as the first and last paragraph margins.
    from docx.shared import Pt
    from docx.oxml import OxmlElement
    plain = root / "plain.docx"
    compact = root / "context.docx"
    explicit = root / "explicit.docx"
    doc = docx.Document()
    style = doc.styles["Normal"]
    style.paragraph_format.space_before = Pt(12)
    style.paragraph_format.space_after = Pt(12)
    for i in range(40):
        doc.add_paragraph(f"Report 2026 {i}")
    doc.save(plain)
    style.element.get_or_add_pPr().append(OxmlElement("w:contextualSpacing"))
    doc.save(compact)
    doc = docx.Document(plain)
    for i, para in enumerate(doc.paragraphs):
        if i:
            para.paragraph_format.space_before = Pt(0)
        if i < 39:
            para.paragraph_format.space_after = Pt(0)
    doc.save(explicit)
    before = compact.read_bytes()
    report = json.loads(cli("query", compact, request={"op": "rendering"}))["result"]
    assert report["contextual_paragraphs"] == 40
    assert len(report["pages"]) == 1
    assert json.loads(cli("query", plain, request={"op": "pages"}))["result"] == 2
    request = {"format": "png", "page": 0, "dpi": 96}
    assert cli("export", compact, request=request) == cli("export", explicit, request=request)
    assert compact.read_bytes() == before
    print("contextual and explicit spacing yield identical 96 DPI previews")


def excel(root):
    source, output = root / "источник.xlsx", root / "отчёт.xlsx"
    book = openpyxl.Workbook()
    sheet = book.active
    sheet.title = "Отдел"
    sheet.append(["Цена", "Всего"])
    sheet.append([5, "=SUM(A2:A3)"])
    sheet.append([10])
    sheet["A2"].font = Font(bold=True, color="00FF0000")
    sheet["A2"].number_format = "#,##0.00"
    sheet.column_dimensions["A"].width = 28
    sheet.freeze_panes = "B2"
    sheet.merge_cells("D1:F1")
    sheet["D1"] = "Диаграмма"
    chart = BarChart()
    chart.add_data(Reference(sheet, min_col=1, min_row=2, max_row=3))
    sheet.add_chart(chart, "D2")
    sheet.conditional_formatting.add("A2:A3", ColorScaleRule(
        start_type="min", start_color="FF0000", end_type="max", end_color="00FF00"))
    validation = DataValidation(type="whole", operator="greaterThan", formula1=0)
    validation.add("A2:A3")
    sheet.add_data_validation(validation)
    book.save(source)
    cli("edit", source, output, request={"op": "excel", "edits": [
        {"sheet": "Отдел", "at": "A2", "values": [[20]]},
        {"sheet": "Отдел", "at": "B3", "values": [[{"formula": "=B2*2"}]]},
    ]})
    old, new = parts(source), parts(output)
    assert new.keys() == old.keys()
    for name in old:
        if name != "xl/worksheets/sheet1.xml":
            assert old[name] == new[name], name
    updated = openpyxl.load_workbook(output).active
    assert updated["A2"].font.bold and updated["A2"].number_format == "#,##0.00"
    assert updated["B2"].value == "=SUM(A2:A3)"
    assert updated["B3"].value == "=B2*2"
    assert updated.freeze_panes == "B2" and len(updated._charts) == 1
    assert len(updated.conditional_formatting) == len(updated.data_validations.dataValidation) == 1
    assert "D1:F1" in updated.merged_cells
    cached = openpyxl.load_workbook(output, data_only=True).active
    assert cached["B2"].value == 30 and cached["B3"].value == 60
    print("openpyxl formulas, caches, chart, formatting and validation OK")


def strict_excel(old, new):
    # openpyxl does not read Strict namespaces. Resolve the first sheet using
    # package relationships and verify the actual cell in the original dialect.
    ns = "{http://purl.oclc.org/ooxml/spreadsheetml/main}"
    rel = "{http://purl.oclc.org/ooxml/officeDocument/relationships}"
    book = ET.fromstring(old["xl/workbook.xml"])
    if book.tag != ns + "workbook":
        return False
    for name in ("_rels/.rels", "[Content_Types].xml", "xl/workbook.xml", "xl/_rels/workbook.xml.rels"):
        assert old[name] == new[name], name
    rid = book.find(f"{ns}sheets/{ns}sheet").get(rel + "id")
    target = next(r.get("Target") for r in ET.fromstring(new["xl/_rels/workbook.xml.rels"])
                  if r.get("Id") == rid)
    name = target[1:] if target.startswith("/") else "xl/" + target
    root = ET.fromstring(new[name])
    assert root.tag == ns + "worksheet"
    cell = root.find(f'.//{ns}c[@r="Z100"]')
    assert cell is not None
    assert "".join(cell.itertext()).strip() == "Rusty-office"
    return True


def strict_sheet(output):
    ns = "{http://purl.oclc.org/ooxml/spreadsheetml/main}"
    rel = "http://purl.oclc.org/ooxml/officeDocument/relationships"
    saved = output.with_name("added-" + output.name)
    cli("edit", output, saved, request={"op": "add_sheet", "name": "Итоги"})
    cli("edit", saved, saved, request={"op": "excel", "edits": [
        {"sheet": "Итоги", "at": "A1", "values": [[40, {"formula": "=A1+2"}]]}]})
    info = json.loads(cli("info", saved))["result"]
    assert info["strict"] and info["sheets"][-1] == "Итоги"
    data = parts(saved)
    book = ET.fromstring(data["xl/workbook.xml"])
    sheet = book.find(f"{ns}sheets")[-1]
    rid = sheet.get("{" + rel + "}id")
    link = next(r for r in ET.fromstring(data["xl/_rels/workbook.xml.rels"])
                if r.get("Id") == rid)
    assert link.get("Type") == rel + "/worksheet"
    root = ET.fromstring(data["xl/" + link.get("Target")])
    assert root.tag == ns + "worksheet"
    cell = root.find(f'.//{ns}c[@r="B1"]')
    assert cell.findtext(ns + "f") == "A1+2"
    assert float(cell.findtext(ns + "v")) == 42


def check_refusal(path, output, request, diagnostic):
    initial = path.read_bytes()
    proc = subprocess.run([BIN, "edit", path, output, "-"],
                          input=json.dumps(request).encode(), capture_output=True)
    assert proc.returncode == 1 and diagnostic.encode() in proc.stderr, proc.stderr
    assert path.read_bytes() == initial and not output.exists()
    print(path.name, "edit declined:", diagnostic)


def check_matrix(source, edited, report):
    # The matrix workbook has scalar formulas, single-cell CSEs and
    # multi-row output ranges. A write to Z100 touches none of their inputs.
    assert report["coverage"] == "partial" and report["requires_excel_recalc"]
    assert report["caches_invalidated"] == 0
    assert json.loads(cli("info", edited))["result"]["requires_excel_recalc"]
    key = "xl/worksheets/sheet1.xml"
    before, after = parts(source), parts(edited)
    assert before.keys() == after.keys()
    for name in before.keys() - {key, "xl/workbook.xml"}:
        assert before[name] == after[name], name
    original = ET.fromstring(before[key])
    saved = ET.fromstring(after[key])
    formulas = [f for f in original.findall(".//{*}f") if f.get("t") == "array"]
    assert len(formulas) == 32
    assert len(saved.findall(".//{*}f")) == len(original.findall(".//{*}f"))
    cells = {c.get("r"): c for c in saved.findall(".//{*}c")}
    for cell in original.findall(".//{*}c"):
        check = cells[cell.get("r")]
        assert cell.get("t") == check.get("t") and cell.findtext("{*}v") == check.findtext("{*}v")
        formula = cell.find("{*}f")
        if formula is not None:
            current = check.find("{*}f")
            assert current is not None and current.attrib == formula.attrib and current.text == formula.text
    calc = ET.fromstring(after["xl/workbook.xml"]).find("{*}calcPr")
    assert calc.get("fullCalcOnLoad") == calc.get("forceFullCalc") == "1"
    assert calc.get("calcCompleted") == "0"
    assert openpyxl.load_workbook(edited, data_only=True).active["H114"].value == -3
    with tempfile.TemporaryDirectory() as tmp:
        target = Path(tmp) / "updated.xlsx"
        body = {"op": "excel", "edits": [
            {"sheet": "Sheet1", "at": "B" + str(row), "values": [[2]]}
            for row in (102, 106, 110, 114, 118)]}
        report = json.loads(cli("edit", edited, target, request=body))["result"]
        assert report["requires_excel_recalc"] and report["caches_invalidated"] == 0
        assert report["caches_updated"] == 37
        values = openpyxl.load_workbook(target, data_only=True).active
        assert values["B114"].value == 2 and values["Z100"].value == "Rusty-office"
        expected = {
            "H102": 3, "I102": 4, "H103": 4, "I103": 6,
            "H106": 2, "I106": 2, "H107": 2, "I107": 3,
            "H110": 2, "H114": 1.5, "I114": -1, "H115": -1, "I115": 1,
            "H118": 6, "I118": 10, "H119": 8, "I119": 13,
        }
        for address, result in expected.items():
            assert abs(values[address].value - result) < 1e-10, (address, values[address].value)
        assert values["J114"].value == values["I116"].value == "#N/A"
        assert openpyxl.load_workbook(target).active["H114"].value.text == "=MINVERSE(B114:C115)"
        uncertain = Path(tmp) / "uncertain.xlsx"
        body = {"op": "excel", "edits": [{"sheet": "Sheet1", "at": "B114", "values": [["text"]]}]}
        report = json.loads(cli("edit", target, uncertain, request=body))["result"]
        assert report["requires_excel_recalc"] and report["caches_invalidated"] > 0
        values = openpyxl.load_workbook(uncertain, data_only=True).active
        assert values["H114"].value is None and values["I115"].value is None
    print("CSE, MMULT, MINVERSE, MDETERM, TRANSPOSE, addition, invalidation and recalc flags OK")


def corpus(root, folder):
    failures = []
    for path in sorted(folder.glob("*")):
        if path.suffix not in {".docx", ".xlsx", ".docm", ".dotm", ".dotx", ".xlsm", ".xltx", ".xltm"}:
            continue
        try:
            output = root / path.name
            info = json.loads(cli("info", path))["result"]
            if path.suffix.startswith(".do"):
                request = {"op": "word", "edits": [{"op": "paragraph", "text": "Rusty-office"}]}
            else:
                request = {"op": "excel", "edits": [
                    {"sheet": info["sheets"][0], "at": "Z100", "values": [["Rusty-office"]]}]}
            if path.name == "workbookProtection_workbook_structure_protected.xlsx":
                check_refusal(path, output, {"op": "add_sheet", "name": "New"}, "unprotected")
                continue
            if path.name in {"sheetProtection_allLocked.xlsx", "workbookProtection_worksheet_protected.xlsx"}:
                check_refusal(path, output, request, "protected worksheet")
                continue
            if path.name == "documentProtection_readonly_no_password.docx":
                assert info["read_only"]
                check_refusal(path, output, request, "read-only")
                continue
            report = json.loads(cli("edit", path, output, request=request))["result"]
            if path.name == "MatrixFormulaEvalTestData.xlsx":
                check_matrix(path, output, report)
            assert json.loads(cli("info", output))["result"]["format"] == info["format"]
            old, new = parts(path), parts(output)
            if path.suffix == ".docx":
                assert docx.Document(output).paragraphs[-1].text == "Rusty-office"
            elif path.suffix.startswith(".do"):
                body = ET.fromstring(new["word/document.xml"])
                assert "Rusty-office" in "".join(body.itertext())
            elif strict_excel(old, new):
                strict_sheet(output)
            else:
                assert openpyxl.load_workbook(output).worksheets[0]["Z100"].value == "Rusty-office"
            for name in old:
                if any(f"/{area}/" in name for area in ("media", "embeddings", "charts")) or name.endswith("vbaProject.bin"):
                    assert new[name] == old[name], name
            print(path.name, "OK")
        except Exception as error:
            print(path.name, "FAILED", repr(error))
            failures.append(path.name)
    if failures:
        raise SystemExit(failures)


def clipboard(root):
    # Start with producer-authored files. Check the persisted fields, not just
    # the in-memory responses, using readers independent of the Rust engine.
    source, target = root / "исходный.docx", root / "вставка.docx"
    doc = docx.Document()
    paragraph = doc.add_paragraph()
    paragraph.add_run("Цена ").bold = True
    paragraph.add_run("товара").italic = True
    doc.add_paragraph("Результат")
    doc.save(source)
    clip = json.loads(cli("query", source, request={
        "op": "copy_word", "range": {"paragraph": 0, "start": 0, "end": 11},
    }))["result"]
    margins = {"left": 20, "right": 10, "top": 15, "bottom": 20}
    setup = {"paper": "a4", "orientation": "landscape", "margins_mm": margins}
    cli("edit", source, target, request={"op": "word", "edits": [
        {"op": "paste", "content": clip, "mode": "source",
         "range": {"paragraph": 1, "start": 0, "end": 9}},
        {"op": "page_setup", "setup": setup},
        {"op": "page_break", "paragraph": 1, "enabled": True},
        {"op": "page_numbers", "prefix": "Стр. ", "total": True},
    ]})
    doc = docx.Document(target)
    pasted = doc.paragraphs[1]
    assert pasted.text == "Цена товара"
    assert pasted.runs[0].bold and pasted.runs[1].italic
    assert pasted.paragraph_format.page_break_before
    section = doc.sections[0]
    assert abs(section.page_width.mm - 297) < 0.05
    assert abs(section.left_margin.mm - 20) < 0.05
    footer = section.footer._element.xml
    assert "PAGE" in footer and "NUMPAGES" in footer
    print("python-docx clipboard, page break, margins and page fields OK")

    source, target = root / "цены.xlsx", root / "вставка.xlsx"
    book = openpyxl.Workbook()
    sheet = book.active
    sheet["A1"] = "Цена"
    sheet["A1"].font = Font(name="Arial", bold=True, color="FF234567")
    sheet["B1"] = 42
    sheet["B1"].number_format = "0.00"
    book.save(source)
    clip = json.loads(cli("query", source, request={
        "op": "copy_range", "sheet": "Sheet", "at": "A1", "rows": 1, "columns": 2,
    }))["result"]
    cli("edit", source, target, request={
        "op": "paste_range", "sheet": "Sheet", "at": "C3", "content": clip, "mode": "source",
    })
    cli("edit", target, target, request={"op": "change_layout", "sheet": "Sheet", "changes": [
        {"action": "page_setup", "setup": {**setup, "grid_lines": True}},
        {"action": "page_breaks", "rows": [5, 10], "columns": [2]},
        {"action": "style", "range": "C4:D5", "format": {
            "rotation": -30, "border": "002244", "family": "Test & Co", "horizontal": "center",
        }},
    ]})
    saved = openpyxl.load_workbook(target).active
    assert saved["C3"].value == "Цена" and saved["C3"].font.bold
    assert saved["D3"].value == 42 and saved["D3"].number_format == "0.00"
    assert saved["C4"].font.name == "Test & Co"
    assert saved["D5"].alignment.textRotation == 120
    assert saved["D5"].border.top.color.rgb == "FF002244"
    assert saved.page_setup.orientation == "landscape"
    assert abs(saved.page_margins.left * 25.4 - 20) < 0.01
    assert saved.print_options.gridLines
    assert [b.id for b in saved.row_breaks.brk] == [5, 10]
    assert [b.id for b in saved.col_breaks.brk] == [2]
    print("openpyxl clipboard, sparse formatting, print setup and manual breaks OK")


def equations(root):
    path = root / "math.docx"
    sample = Path(__file__).resolve().parents[1] / "examples/equations.json"
    cli("new-word", path, sample)
    saved = docx.Document(path)
    ns = {"m": "http://schemas.openxmlformats.org/officeDocument/2006/math"}
    body = ET.fromstring(parts(path)["word/document.xml"])
    assert len(body.findall(".//m:oMath", ns)) == 6
    for name in ("f", "rad", "sSup", "sSub", "m", "nary"):
        assert body.find(f".//m:{name}", ns) is not None, name
    assert "имеет два" in saved.paragraphs[1].text
    saved.save(path)
    paragraphs = json.loads(cli("query", path, request={"op": "paragraphs", "start": 0, "count": 20}))["result"]
    assert sum(len(p["equations"]) for p in paragraphs) == 6
    assert paragraphs[1]["equations"][0]["before_run"] == 1
    print("python-docx OfficeMath equations and text order OK")


def backup(root):
    import shutil
    work = root / "work"
    work.mkdir()
    source = work / "договор.docx"
    cli("new-word", source, request={"op": "word", "edits": [
        {"op": "paragraph", "text": "Первая редакция"}]})
    snapshot = source.read_bytes()
    store = root / "archive"
    version = cli("backup", source, store).decode().strip()
    assert json.loads(cli("backup-versions", store))[0]["id"] == version
    shutil.rmtree(work)
    copy = root / "восстановлено.docx"
    cli("recover-backup", store, copy, version)
    assert copy.read_bytes() == snapshot
    print("independent backup and recovery after directory loss OK")


with tempfile.TemporaryDirectory() as tmp:
    if len(sys.argv) > 2:
        corpus(Path(tmp), Path(sys.argv[2]))
        if sys.argv[3:] == ["--compare"]:
            project = Path(__file__).with_name("validate-ooxml")
            subprocess.run(["dotnet", "run", "--project", project, "-c", "Release", "--",
                            "--compare", sys.argv[2], tmp], check=True)
    else:
        word(Path(tmp))
        word_spacing(Path(tmp))
        excel(Path(tmp))
        backup(Path(tmp))
        clipboard(Path(tmp))
        equations(Path(tmp))
