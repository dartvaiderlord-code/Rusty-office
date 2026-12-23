"""Recreate independent XLSX samples. No Rusty Office code or input files."""
import datetime
from pathlib import Path
from zipfile import ZipFile, ZipInfo, ZIP_DEFLATED

import openpyxl
import xlsxwriter
from openpyxl.formatting.rule import CellIsRule
from openpyxl.styles import Font, PatternFill
from openpyxl.styles.differential import DifferentialStyle
from openpyxl.styles.table import TableStyle, TableStyleElement
from openpyxl.worksheet.table import Table, TableStyleInfo, TableColumn
from openpyxl.worksheet.filters import AutoFilter

root = Path(__file__).parent
stamp = datetime.datetime(2025, 1, 1)

# XlsxWriter 3.3.5. Relative table relationship, one data table,
# formatting exceptions and a hidden row independent of the filter.
with xlsxwriter.Workbook(root / "native-table.xlsx") as wb:
    wb.set_properties({"created": stamp})
    ws = wb.add_worksheet("Поставки")
    ws.set_column("B:F", 19)
    data = [
        ["Север", "Москва", 12, 3350.00, 0.21],
        ["Юг", "Казань", 20, 7210.50, 0.41],
        ["Север", "Тверь", 8, 1770.25, 0.13],
        ["Юг", "Самара", 6, 2900.00, 0.19],
        ["Запад", "Псков", 15, 5200.00, 0.23],
        ["Север", "Киров", 7, 1999.00, 0.18],
    ]
    ws.add_table("B2:F8", {
        "name": "Orders", "style": "Table Style Medium 9",
        "first_column": True, "data": data,
        "columns": [
            {"header": "Регион"}, {"header": "Город"}, {"header": "Заказы"},
            {"header": "Выручка", "format": wb.add_format({"num_format": '#,##0.00'})},
            {"header": "Доля", "format": wb.add_format({"num_format": '0%'})},
        ],
    })
    ws.write("C3", "Москва", wb.add_format({"bg_color": "#FFE599", "font_color": "#713600"}))
    ws.conditional_format("D3:D8", {
        "type": "cell", "criteria": ">", "value": 15,
        "format": wb.add_format({"bg_color": "#C6EFCE", "font_color": "#006100"}),
    })
    ws.set_row(7, None, None, {"hidden": True})

# openpyxl 3.1.5. Absolute relationships, custom styles, two row stripes,
# a totals row, column-level overrides, a separate headerless table.
wb = openpyxl.Workbook()
wb.properties.created = stamp
ws = wb.active
ws.title = "Отчёт"
for line in [
    ["Канал", "Товар", "Сумма"],
    ["Сайт", "Книга", 450],
    ["Почта", "Блокнот", 320],
    ["Сайт", "Бумага", 240],
    ["Склад", "Карандаш", 35],
    ["Итого", "", "=SUM(C2:C5)"],
]:
    ws.append(line)
for col in "ABCDEFG":
    ws.column_dimensions[col].width = 18


def style(fill=None, **font):
    paint = PatternFill("solid", fgColor=fill) if fill else None
    dxf = DifferentialStyle(font=Font(**font), fill=paint)
    return wb._differential_styles.add(dxf)


elements = [
    TableStyleElement(type="headerRow", dxfId=style("FF185A57", b=True, color="FFFFFFFF")),
    TableStyleElement(type="firstRowStripe", dxfId=style("FFDEEFE9"), size=2),
    TableStyleElement(type="secondRowStripe", dxfId=style("FFF9F1DF"), size=1),
    TableStyleElement(type="lastColumn", dxfId=style(b=True, color="FF005750")),
    TableStyleElement(type="totalRow", dxfId=style("FF273E56", b=True, color="FFFFFFFF")),
    TableStyleElement(type="firstTotalCell", dxfId=style(color="FFFFD685")),
]
wb._table_styles.tableStyle.append(TableStyle(
    name="Изумруд", table=True, pivot=False, count=len(elements), tableStyleElement=elements
))
ws.add_table(Table(
    displayName="Sales", ref="A1:C6", totalsRowCount=1, totalsRowShown=True,
    tableStyleInfo=TableStyleInfo(name="Изумруд", showRowStripes=True, showLastColumn=True),
    autoFilter=AutoFilter(ref="A1:C5"),
    tableColumns=[TableColumn(id=1, name="Канал", totalsRowLabel="Итого"),
                  TableColumn(id=2, name="Товар", dataDxfId=style(i=True)),
                  TableColumn(id=3, name="Сумма", totalsRowFunction="sum")],
))
ws["B3"].fill = PatternFill("solid", fgColor="FFF8D6D0")
ws["C2"].number_format = '#,##0" ₽"'
for r in range(2, 6):
    for c in range(5, 8):
        ws.cell(r, c, r * c)
ws.add_table(Table(
    displayName="Costs", ref="E2:G5", headerRowCount=0,
    tableStyleInfo=TableStyleInfo(name="TableStyleMedium4", showColumnStripes=True),
))
path = root / "table-styles.xlsx"
wb.save(path)
with ZipFile(path) as source:
    files = [(name, source.read(name)) for name in source.namelist()]
with ZipFile(path, "w") as out:
    for name, content in files:
        if name == "docProps/core.xml":
            import re
            content = re.sub(rb"(<dcterms:modified[^>]*>).*?(</dcterms:modified>)",
                             rb"\g<1>2025-01-01T00:00:00Z\g<2>", content)
        out.writestr(ZipInfo(name), content, compress_type=ZIP_DEFLATED)
