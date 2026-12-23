"""Reopen native edits in independent Python Office readers, including PivotCache records."""
from pathlib import Path
import sys
import tempfile
from zipfile import ZipFile
from xml.etree import ElementTree as ET

from docx import Document
from openpyxl import Workbook, load_workbook
from openpyxl.chart import BarChart, LineChart, PieChart
from openpyxl.styles import Font

from check_edits import request, check_parts


def word(binary, tmp):
    f = tmp / "proposal.docx"
    doc = Document()
    p = doc.add_paragraph()
    p.add_run("Бюджет 🚀 ")
    p.add_run("2025").bold = True
    p.add_run(" г.")
    section = doc.sections[0]
    section.header.paragraphs[0].add_run("Макет").bold = True
    section.footer.paragraphs[0].add_run("Склад").italic = True
    doc.save(f)
    parts = request(binary, f, dict(op="word_stories"))
    patch = []
    for part in parts:
        fragment, = part["fragments"]
        patch.append({"op": "patch_story", "part": part["part"], "index": fragment["index"],
                      "from": fragment["text"], "text": " " + fragment["text"] + " & Ко "})
    assert len(patch) == 2, parts
    copy = tmp / "headers.docx"
    request(binary, f, dict(op="word", edits=patch), copy)
    check_parts(f, copy, {part["part"] for part in parts}, ["word/header", "word/footer"])
    changed = Document(copy).sections[0]
    assert changed.header.paragraphs[0].text == " Макет & Ко "
    assert changed.header.paragraphs[0].runs[0].bold
    assert changed.footer.paragraphs[0].text == " Склад & Ко "
    assert changed.footer.paragraphs[0].runs[0].italic
    request(binary, copy, dict(op="word", edits=patch), tmp / "stale-header.docx", reject=True)
    print("Both Word stories, whitespace, styles and unchanged package parts OK")
    tracked = tmp / "tracked.docx"
    change = dict(paragraph=0, start=9, end=13, text="2026", author="А & Б", **{"from": p.text})
    request(binary, f, dict(op="track_change", change=change), tracked)
    changes = request(binary, tracked, dict(op="review_changes"))
    assert [(r["kind"], r["text"], r["author"]) for r in changes] == [
        ("delete", "2025", "А & Б"), ("insert", "2026", "А & Б")
    ], changes
    for accept in (True, False):
        out = tmp / f"decision-{accept}.docx"
        request(binary, tracked, dict(op="review_decision", accept=accept), out)
        para = Document(out).paragraphs[0]
        year = "2026" if accept else "2025"
        assert para.text == f"Бюджет 🚀 {year} г.", para.text
        assert any(r.bold and r.text == year for r in para.runs)
        assert not request(binary, out, dict(op="review_changes"))
    request(binary, tracked, dict(op="review_decision", accept=True, revision=10),
            tmp / "stale.docx", reject=True)
    return tracked


def spreadsheet(binary, tmp):
    src = tmp / "sales.xlsx"
    book = Workbook()
    sheet = book.active
    sheet.title = "Sales"
    sheet.append(["City", "Product", "Qty"])
    for row in [["Омск", "A", 10], ["Пермь", "B", 3], ["Омск", "B", 4], ["Омск", "A", 2]]:
        sheet.append(row)
    sheet["C4"].font = Font(bold=True)
    book.save(src)
    sorted_file = tmp / "multi.xlsx"
    request(binary, src, dict(op="sort_range", sheet="Sales", range="A1:C5",
                              header=True, column=1, descending=True,
                              then_by=[dict(column=2, descending=False),
                                       dict(column=3, descending=False)]), sorted_file)
    result = load_workbook(sorted_file).active
    assert [c.value for c in result["C"]] == ["Qty", 3, 2, 10, 4], list(result.values)
    assert result["C5"].font.bold and not result["C4"].font.bold
    risk = tmp / "calculation.xlsx"
    aux = book.create_sheet("Hidden")
    aux.sheet_state = "veryHidden"
    aux["A1"] = "#N/A"
    book.calculation.calcMode = "manual"
    book.save(risk)
    diag = request(binary, risk, dict(op="compatibility"))["features"]
    for key in ["very_hidden_sheets", "manual_calculation", "error_cells"]:
        assert diag[key] == 1, diag
    book.remove(aux)
    book.calculation.calcMode = "auto"
    print("Three sort keys, moved formatting and hidden sheet diagnostics OK")
    formulas = tmp / "formulas.xlsx"
    book.create_sheet("Totals")["B2"] = "=SUM('Sales'!$C$2:$C$5)"
    book.save(formulas)
    for i, (axis, idx, count, delete, ref, pos) in enumerate([
        ("row", 3, 2, False, "$C$2:$C$7", "C6"),
        ("column", 3, 1, False, "$D$2:$D$7", "D6"),
        ("row", 3, 2, True, "$D$2:$D$5", "D4"),
        ("column", 3, 1, True, "$C$2:$C$5", "C4"),
    ]):
        out = tmp / f"shifted-{i}.xlsx"
        request(binary, formulas, dict(op="shift_cells", sheet="Sales", index=idx,
                                      axis=axis, count=count, delete=delete), out)
        wb = load_workbook(out)
        assert ref in wb["Totals"]["B2"].value, wb["Totals"]["B2"].value
        assert wb["Sales"][pos].value == 4 and wb["Sales"][pos].font.bold
        assert load_workbook(out, data_only=True)["Totals"]["B2"].value == 19
        formulas = out

    source = src
    for kind, cls in [("column", BarChart), ("bar", BarChart), ("line", LineChart), ("pie", PieChart)]:
        out = tmp / f"{kind}.xlsx"
        edit = dict(kind=kind, title="А & Б", range="B1:C5")
        edit.update(dict(action="create", anchor="E2") if source == src else dict(action="replace", index=0))
        request(binary, source, dict(op="edit_chart", sheet="Sales", chart=edit), out)
        chart, = load_workbook(out).active._charts
        assert isinstance(chart, cls) and chart.title.tx.rich.p[0].r[0].t == "А & Б"
        values = chart.series[0].val.numRef
        assert values.f.endswith("!$C$2:$C$5"), values.f
        assert [p.v for p in values.numCache.pt] == [10, 3, 4, 2]
        source = out
    shifted = tmp / "shifted-chart.xlsx"
    request(binary, source, dict(op="shift_cells", sheet="Sales", axis="row",
                                 index=3, count=2, delete=False), shifted)
    series = load_workbook(shifted).active._charts[0].series[0].val.numRef
    assert series.f.endswith("!$C$2:$C$7") and series.numCache.ptCount == 6, series
    assert [(p.idx, p.v) for p in series.numCache.pt] == [(0, 10), (3, 3), (4, 4), (5, 2)]
    refreshed = tmp / "refreshed-chart.xlsx"
    request(binary, shifted, {"op": "excel", "edits": [
        {"sheet": "Sales", "at": "C3", "values": [[{"formula": "=C2+5"}]]}
    ]}, refreshed)
    points = load_workbook(refreshed).active._charts[0].series[0].val.numRef.numCache.pt
    assert [(p.idx, p.v) for p in points] == [(0, 10), (1, 15), (3, 3), (4, 4), (5, 2)]
    print("Updated chart references, sparse indices and cache after formula edit OK")
    plain = tmp / "plain.xlsx"
    request(binary, source, dict(op="edit_chart", sheet="Sales", chart=dict(action="delete", index=0)), plain)
    assert not load_workbook(plain).active._charts

    for fn, total in [("sum", 19), ("count", 4), ("average", 4.75)]:
        pivot = tmp / f"{fn}.xlsx"
        params = dict(sheet="Sales", range="A1:C5", target="Отчёт", row=1, column=2, value=3, function=fn)
        request(binary, src, dict(op="pivot_table", pivot=params), pivot)
        report = load_workbook(pivot, data_only=True)["Отчёт"]
        pt, = report._pivots
        assert report["D5"].value == total, list(report.values)
        assert pt.cache.cacheSource.worksheetSource.ref == "A1:C5"
        assert pt.cache.recordCount == 4 and pt.dataFields[0].subtotal == fn
        with ZipFile(pivot) as z:
            records, = (n for n in z.namelist() if n.startswith("xl/pivotCache/pivotCacheRecords"))
            assert len(ET.fromstring(z.read(records))) == 4
    return source, pivot


if __name__ == "__main__":
    with tempfile.TemporaryDirectory() as folder:
        root = Path(folder)
        cli = sys.argv[1]
        tracked = word(cli, root)
        print("Tracked insertion/deletion, author, accepted and rejected formatting OK")
        chart, pivot = spreadsheet(cli, root)
        print("Cross-sheet shifts, formula caches, four charts, three pivot aggregations OK")
        for filename, key, count in [(tracked, "revisions", 2), (pivot, "pivots", 1), (chart, "charts", 1)]:
            data = request(cli, filename, dict(op="compatibility"))
            assert data["features"][key] == count and data["skipped_parts"] == 0, data
        print("Compatibility inventory for DOCX and XLSX OK")

        if len(sys.argv) > 2:
            corpus = Path(sys.argv[2])
            cases = {
                "SimpleMacro.docm": "vba",
                "SimpleMacro.xlsm": "vba",
                "WordWithAttachments.docx": "embedded",
                "ExcelPivotTableSample.xlsx": "pivots",
                "WithChart.xlsx": "charts",
                "WithTable.xlsx": "tables",
                "WithConditionalFormatting.xlsx": "conditional",
                "MatrixFormulaEvalTestData.xlsx": "special_formulas",
                "TestShiftRowSharedFormula.xlsx": "special_formulas",
                "sheetProtection_allLocked.xlsx": "protected_sheets",
            }
            for name, key in cases.items():
                sample = request(cli, corpus / name, dict(op="compatibility"))
                print("POI inventory", name, sample)
                assert sample["features"].get(key, 0) > 0 and not sample["skipped_parts"], (name, sample)
            assert request(cli, corpus / "SampleSS.strict.xlsx", dict(op="compatibility"))["strict"]
            print("External Office feature inventory OK")
