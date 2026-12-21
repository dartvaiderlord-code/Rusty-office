"""Generate an independent workbook for the optional Green chart reader test."""
from io import BytesIO
from pathlib import Path
from xml.etree import ElementTree as ET
from zipfile import ZipFile
import sys

from openpyxl import Workbook, load_workbook
from openpyxl.chart import BarChart, LineChart, PieChart, Reference


def make_charts(path):
    book = Workbook()
    sheet = book.active
    sheet.title = "Orders"
    sheet.append(["Month", "Units", "Total"])
    sheet.append(["January", 10, 100])
    sheet.append(["February", 15, 195])
    sheet.append(["March", 20, 400])
    for chart, title, first, last, position in [
        (BarChart(), "Orders by month", 2, 3, "E1"),
        (LineChart(), "Units", 2, 2, "E18"),
        (PieChart(), "Total", 3, 3, "E35"),
    ]:
        chart.title = title
        if isinstance(chart, BarChart):
            chart.type = "col"
            chart.grouping = "clustered"
        if not isinstance(chart, PieChart):
            chart.x_axis.title = "Month"
            chart.y_axis.title = "Value"
        chart.add_data(Reference(sheet, min_col=first, max_col=last,
                                 min_row=1, max_row=4), titles_from_data=True)
        chart.set_categories(Reference(sheet, min_col=1, min_row=2, max_row=4))
        sheet.add_chart(chart, position)
    book.save(path)
    assert len(load_workbook(path).active._charts) == 3


def make_demo(path):
    from openpyxl.formatting.rule import ColorScaleRule
    from openpyxl.styles import Alignment, Font, PatternFill
    from openpyxl.worksheet.datavalidation import DataValidation

    book = Workbook()
    summary = book.active
    summary.title = "Продажи"
    summary.append(["Месяц", "План", "Заказы"])
    for row in [("Январь", 120, 125), ("Февраль", 160, 178), ("Март", 225, 213),
                ("Апрель", 200, 195), ("Май", 245, 271), ("Июнь", 280, 298)]:
        summary.append(row)
    for chart, title, first, position in [
        (BarChart(), "План и фактические заказы", 2, "E2"),
        (LineChart(), "Заказы за полугодие", 3, "E19"),
        (PieChart(), "Доля заказов по месяцам", 3, "E36"),
    ]:
        chart.title = title
        if isinstance(chart, BarChart):
            chart.type = "col"
            chart.grouping = "clustered"
        chart.add_data(Reference(summary, min_col=first, max_col=3, min_row=1, max_row=7),
                       titles_from_data=True)
        chart.set_categories(Reference(summary, min_col=1, min_row=2, max_row=7))
        summary.add_chart(chart, position)
    summary.conditional_formatting.add("C2:C7", ColorScaleRule(
        start_type="min", start_color="FFEAF4FF", end_type="max", end_color="FF71C5A8"))

    orders = book.create_sheet("Реестр")
    orders.append(["Номер", "Город", "Сумма, ₽", "Статус"])
    for row in [(207, "Казань", 3700, "В пути"), (208, "Ростов-на-Дону", 6200, "Доставлен"),
                (209, "Омск", 4800, "В работе"), (210, "Казань", 9100, "Доставлен"),
                (211, "Новосибирск", 6200, "В работе"), (212, "Омск", 2400, "В пути")]:
        orders.append(row)
    orders.auto_filter.ref = "A1:D7"
    status = DataValidation(type="list", formula1='"В работе,В пути,Доставлен"')
    orders.add_data_validation(status)
    status.add("D2:D7")
    for sheet in (summary, orders):
        sheet.freeze_panes = "A2"
        sheet.row_dimensions[1].height = 25
        for cell in sheet[1]:
            cell.font = Font(name="Calibri", bold=True, color="FFFFFFFF")
            cell.fill = PatternFill("solid", fgColor="FF185C4A")
            cell.alignment = Alignment(vertical="center")
            sheet.column_dimensions[cell.column_letter].width = 23
        for row in sheet.iter_rows(min_row=2):
            sheet.row_dimensions[row[0].row].height = 20
            if row[0].row % 2:
                for cell in row:
                    cell.fill = PatternFill("solid", fgColor="FFF1F6F5")
    # openpyxl writes name first. Use the font element sequence expected
    # by the Microsoft 365 validator for the demo's two generated fonts.
    data = BytesIO()
    book.save(data)
    ns = "http://schemas.openxmlformats.org/spreadsheetml/2006/main"
    ET.register_namespace("", ns)
    order = ["b", "sz", "color", "name", "family", "scheme"]
    with ZipFile(data) as orig, ZipFile(path, "w") as out:
        for item in orig.infolist():
            xml = orig.read(item)
            if item.filename == "xl/styles.xml":
                tree = ET.fromstring(xml)
                for font in tree.findall("{*}fonts/{*}font"):
                    font[:] = sorted(font, key=lambda elem: order.index(elem.tag.split("}")[-1]))
                xml = ET.tostring(tree, encoding="utf-8")
            out.writestr(item, xml)


if __name__ == "__main__":
    (make_demo if "--demo" in sys.argv else make_charts)(Path(sys.argv[1]))
