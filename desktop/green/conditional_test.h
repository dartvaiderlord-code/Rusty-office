#pragma once
#include <zip.h>

// Use a real OOXML package for an edit and reopen. The rules are authored here,
// independently of Green's read-only conditional-formatting implementation.
static void checkConditionalFormats() {
    const QByteArray styleXml = R"xml(<styleSheet xmlns="http://schemas.openxmlformats.org/spreadsheetml/2006/main">
 <fonts count="1"><font><sz val="11"/><name val="Calibri"/></font></fonts>
 <fills count="2"><fill><patternFill patternType="none"/></fill><fill><patternFill patternType="gray125"/></fill></fills>
 <borders count="1"><border><left/><right/><top/><bottom/><diagonal/></border></borders>
 <cellStyleXfs count="1"><xf numFmtId="0" fontId="0" fillId="0" borderId="0"/></cellStyleXfs>
 <cellXfs count="1"><xf numFmtId="0" fontId="0" fillId="0" borderId="0" xfId="0"/></cellXfs>
 <cellStyles count="1"><cellStyle name="Normal" xfId="0" builtinId="0"/></cellStyles>
 <dxfs count="2">
  <dxf><font><b/><color rgb="FFB01020"/></font><fill><patternFill><bgColor rgb="FFFFE0E0"/></patternFill></fill></dxf>
  <dxf><font><i/></font><fill><patternFill patternType="solid"><fgColor indexed="11"/></patternFill></fill></dxf>
 </dxfs></styleSheet>)xml";
    const QByteArray worksheet = R"xml(<worksheet xmlns="http://schemas.openxmlformats.org/spreadsheetml/2006/main">
 <sheetData>
  <row r="1"><c r="A1"><v>5</v></c><c r="B1"><v>0</v></c><c r="C1"><v>-20</v></c><c r="D1" t="inlineStr"><is><t>Late</t></is></c><c r="E1" t="inlineStr"><is><t>Code</t></is></c></row>
  <row r="2"><c r="A2"><v>20</v></c><c r="B2"><v>50</v></c><c r="C2"><v>20</v></c><c r="D2"><v>3</v></c><c r="E2" t="inlineStr"><is><t>CODE</t></is></c></row>
  <row r="3"><c r="A3"><v>42</v></c><c r="B3"><v>100</v></c><c r="E3"><v>1</v></c></row>
 </sheetData>
 <conditionalFormatting sqref="A1:A3 F1:F3">
  <cfRule type="cellIs" dxfId="1" priority="3" operator="greaterThan"><formula>2</formula></cfRule>
  <cfRule type="cellIs" dxfId="0" priority="1" stopIfTrue="1" operator="between"><formula>10</formula><formula>21</formula></cfRule>
 </conditionalFormatting>
 <conditionalFormatting sqref="B1:B1048576">
  <cfRule type="colorScale" priority="4"><colorScale><cfvo type="min"/><cfvo type="percent" val="50"/><cfvo type="max"/>
   <color rgb="FFFF0000"/><color rgb="FFFFFF00"/><color rgb="FF00FF00"/></colorScale></cfRule>
 </conditionalFormatting>
 <conditionalFormatting sqref="C1:C2">
  <cfRule type="dataBar" priority="5"><dataBar showValue="0"><cfvo type="min"/><cfvo type="max"/><color rgb="FF0088FF"/></dataBar></cfRule>
 </conditionalFormatting>
 <conditionalFormatting sqref="D1"><cfRule type="containsText" dxfId="0" priority="6" operator="containsText" text="at"/></conditionalFormatting>
 <conditionalFormatting sqref="D2:D9"><cfRule type="expression" dxfId="1" priority="7"><formula>$A2&gt;10</formula></cfRule></conditionalFormatting>
 <conditionalFormatting sqref="E1:E1048576">
  <cfRule type="duplicateValues" dxfId="0" priority="8"/>
  <cfRule type="uniqueValues" dxfId="1" priority="9"/>
 </conditionalFormatting>
</worksheet>)xml";
    QTemporaryDir tmp;
    REQUIRE(tmp.isValid());
    const QString file = tmp.filePath("conditional.xlsx");
    Engine fresh;
    fresh.open({}, "xlsx");
    writeBytes(file, fresh.output("original"));
    auto archive = zip_open(QFile::encodeName(file).constData(), 0, nullptr);
    REQUIRE(archive);
    auto replace = [&](const char *name, const QByteArray &bytes) {
        auto src = zip_source_buffer(archive, bytes.constData(), bytes.size(), 0);
        REQUIRE(src && zip_file_add(archive, name, src, ZIP_FL_OVERWRITE) >= 0);
    };
    replace("xl/styles.xml", styleXml);
    replace("xl/worksheets/sheet1.xml", worksheet);
    REQUIRE(zip_close(archive) == 0);

    Worker worker;
    Cells model(worker, nullptr);
    model.report = [](QString error) { qFatal("%s", qPrintable(error)); };
    worker.run([&](Engine &e) {
        auto info = e.open(file, "xlsx");
        model.sheet.read(e, info["sheets"].toArray().at(0).toString());
    }, false);
    auto fill = [&](int row, int col) { return model.index(row, col).data(Qt::BackgroundRole).value<QColor>(); };
    REQUIRE(fill(0, 0) == QColor("#00FF00"));
    REQUIRE(fill(1, 0) == QColor("#FFE0E0"));
    const auto font = model.index(1, 0).data(Qt::FontRole).value<QFont>();
    REQUIRE(font.bold() && !font.italic());
    REQUIRE(!model.sheet.format(1, 0).contains("fill"));
    REQUIRE(fill(0, 1) == QColor("#FF0000"));
    REQUIRE(fill(1, 1) == QColor("#FFFF00"));
    REQUIRE(fill(2, 1) == QColor("#00FF00"));
    REQUIRE(fill(0, 3) == QColor("#FFE0E0"));
    REQUIRE(fill(1, 3) == QColor("#00FF00"));
    REQUIRE(fill(0, 4) == QColor("#FFE0E0") && fill(1, 4) == QColor("#FFE0E0"));
    REQUIRE(fill(2, 4) == QColor("#00FF00"));
    REQUIRE(!model.index(Rows - 1, 4).data(Qt::BackgroundRole).isValid());
    auto bar = model.index(1, 2).data(Qt::BackgroundRole).value<QBrush>();
    REQUIRE(bar.gradient() && model.index(1, 2).data().toString().isEmpty());
    REQUIRE(model.index(1, 2).data(Qt::EditRole).toString() == "20");
    QImage raster(100, 8, QImage::Format_RGB32);
    QPainter painter(&raster);
    painter.fillRect(raster.rect(), bar);
    painter.end();
    REQUIRE(raster.pixelColor(20, 4) == QColor(Qt::white));
    REQUIRE(raster.pixelColor(70, 4).red() < 200);
    auto saved = tmp.filePath("reopen.xlsx");
    worker.run([&](Engine &e) {
        Obj edit{{"sheet", model.sheet.name}, {"at", "B3"}, {"values", Array{Array{200}}}};
        Obj code{{"sheet", model.sheet.name}, {"at", "E2"}, {"values", Array{Array{"Changed"}}}};
        e.request({{"op", "excel"}, {"edits", Array{edit, code}}});
        model.sheet.refreshScales(e);
        e.save(saved);
    }, false);
    model.invalidate();
    REQUIRE(fill(1, 1) == QColor("#FF8000"));
    REQUIRE(fill(0, 4) == QColor("#00FF00") && fill(1, 4) == QColor("#00FF00"));
    worker.run([&](Engine &e) {
        e.open(saved, "xlsx");
        model.sheet.read(e, model.sheet.name);
    }, false);
    model.invalidate();
    REQUIRE(fill(1, 1) == QColor("#FF8000") && fill(1, 0) == QColor("#FFE0E0"));
    REQUIRE(fill(0, 4) == QColor("#00FF00") && fill(1, 4) == QColor("#00FF00"));
    qInfo() << "Conditional styles, gradients, bars, duplicate values and worksheet round-trip OK";
}
