"""Cross-check Word layout, Excel tables and embedded artwork with independent readers."""
import json
from pathlib import Path
import sys
import tempfile
from zipfile import ZipFile

from docx import Document
from docx.enum.text import WD_LINE_SPACING
from openpyxl import load_workbook

from check_edits import request
from layout_fixture import generate

binary, corpus = map(Path, sys.argv[1:3])
manifest = json.loads(Path(__file__).with_name("layout.json").read_text())
numbers = dict(docx=0, xlsx=0, sheets=0, tables=0)
for name in manifest:
    path = corpus / Path(name).name
    info = request(binary, path, dict(op="info"))
    numbers[info["format"]] += 1
    if name.endswith(".docx"):
        paragraphs = request(binary, path, dict(op="paragraphs", start=0, count=200))
        assert len(paragraphs) == min(200, info["paragraphs"]), name
        if info["tables"]:
            props = request(binary, path, dict(op="table_properties"))
            assert len(props) == info["tables"], name
    else:
        if path.name == "SimpleScatterChart.xlsx":
            assert info["chart_sheets"] == ["Chart1"]
        for sheet in info["sheets"]:
            if sheet in info.get("chart_sheets", []):
                continue
            layout = request(binary, path, dict(op="layout", sheet=sheet))
            numbers["sheets"] += 1
            numbers["tables"] += len(layout["tables"])
assert numbers["docx"] == 14 and numbers["xlsx"] == 11 and numbers["tables"] >= 5, numbers
print("Apache POI layout samples OK", numbers)

with tempfile.TemporaryDirectory() as directory:
    tmp = Path(directory)
    source = corpus / "ExcelTables.xlsx"
    book = tmp / "tables.xlsx"
    request(binary, source, dict(op="excel", edits=[dict(sheet="ExcelTable", at="B2", values=[[45]])]), book)
    reopened = load_workbook(book)
    assert reopened.active["B2"].value == 45
    assert reopened.defined_names["TableAsRangeName"].value == "TableName[#All]"
    assert load_workbook(book, data_only=True).active["C2"].value == 4
    with ZipFile(source) as original, ZipFile(book) as edited:
        for part in ["xl/workbook.xml", "xl/tables/table1.xml"]:
            assert original.read(part) == edited.read(part)
    source = corpus / "picture.xlsx"
    before = request(binary, source, dict(op="sheet_pictures", sheet="Sheet1"))
    assert before[0]["at"] == "C1"
    copied = tmp / "picture-edited.xlsx"
    request(binary, source, dict(op="excel", edits=[dict(sheet="Sheet2", at="A1", values=[[3]])]), copied)
    assert request(binary, copied, dict(op="sheet_pictures", sheet="Sheet1")) == before
    with ZipFile(source) as original, ZipFile(copied) as edited:
        assert original.read(before[0]["part"]) == edited.read(before[0]["part"])
    print("Excel structured name, formula cache, Unix archive, picture and unchanged table OK")

    path = tmp / "mixed.docx"
    generate(binary, path, Path("target/desktop/test-blue/blue-word-tables.png"))
    doc = Document(path)
    assert len(doc.inline_shapes) == len(doc.tables) == 1
    assert doc.paragraphs[5].paragraph_format.page_break_before
    p = doc.paragraphs[2]
    assert p._p.xpath("./w:r/w:tab") and p.text == "Серия А\t12 измерений"
    assert p.paragraph_format.line_spacing.pt == 24
    assert p.paragraph_format.line_spacing_rule == WD_LINE_SPACING.EXACTLY
    assert doc.paragraphs[3].paragraph_format.line_spacing_rule == WD_LINE_SPACING.AT_LEAST
    assert p.paragraph_format.tab_stops[0].position.pt == 440
    assert doc.paragraphs[1]._p.xpath('./w:pPr/w:rPr/w:sz/@w:val') == ["48"]
    assert doc.paragraphs[4]._p.xpath('./m:oMath/m:f')
    paragraphs = request(binary, path, dict(op="paragraphs", start=0, count=20))
    assert len(paragraphs[4]["equations"]) == 1
    for i, bad in enumerate([{"line": {"exact_pt": -1}}, {"tabs": [{"position_pt": 20, "align": "invalid"}]},
                             {"tabs": [{"position_pt": 30, "align": "left"}]*2}]):
        request(binary, path, dict(op="word", edits=[dict(op="patch_paragraph_layout", paragraph=2,
                layout=bad)]), tmp / f"invalid-{i}.docx", reject=True)
    print("Word tabs, page break, exact and minimum heights, empty paragraph, picture and equation OK")
