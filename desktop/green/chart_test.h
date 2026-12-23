#pragma once
#include "charts.h"
#include <zip.h>

static void checkChartPainting(const SheetCharts::Chart &chart) {
    QImage image(800, 480, QImage::Format_RGB32);
    QPainter painter(&image);
    SheetCharts::paint(painter, image.rect(), chart);
    painter.end();
    int blue = 0;
    for (int y = 55; y < 400; ++y)
        for (int x = 95; x < 560; ++x)
            if (image.pixelColor(x, y) == QColor("#4472c4"))
                ++blue;
    REQUIRE(blue > 40);
}

static void checkOpenPyxlCharts() {
    const auto path = qEnvironmentVariable("RUSTY_TEST_CHARTS");
    if (path.isEmpty())
        return;
    Engine book;
    book.open(path, "xlsx");
    auto charts = SheetCharts::read(book, "Orders");
    REQUIRE(charts.size() == 3);
    QSet<int> seen;
    for (const auto &chart : charts) {
        REQUIRE(chart.problem.isEmpty() && chart.count() == 3);
        REQUIRE(chart.label(1) == "February");
        seen.insert(chart.type);
        if (chart.type == SheetCharts::Chart::Column) {
            REQUIRE(chart.series.size() == 2 && chart.series[0].name == "Units");
            REQUIRE(chart.series[1].name == "Total" && chart.series[1].values[1] == 195);
        } else if (chart.type == SheetCharts::Chart::Line)
            REQUIRE(chart.series.size() == 1 && chart.series[0].values[2] == 20);
        else
            REQUIRE(chart.type == SheetCharts::Chart::Pie && chart.series[0].values[0] == 100);
        checkChartPainting(chart);
    }
    REQUIRE(seen.size() == 3);
    qInfo() << "External openpyxl chart workbook OK";
}

// Build an actual two-sheet XLSX. The drawing and charts below use the
// relationship structure of an openpyxl workbook with five one-cell anchors.
static void checkSheetCharts() {
    using namespace SheetCharts;
    checkOpenPyxlCharts();
    QTemporaryDir tmp;
    REQUIRE(tmp.isValid());
    Engine book;
    book.file({{"op", "new_excel"}, {"sheets", Array{"Отчёт", "Данные"}}});
    Obj edit{{"sheet", "Данные"}, {"at", "A1"}, {"values", Array{
        Array{"Месяц", "Заказы", "План"}, Array{"Май", 3, 2}, Array{"Июнь", 4, -3}, Array{"Июль", 6, 8}}}};
    book.request({{"op", "excel"}, {"edits", Array{edit}}});
    const auto bytes = book.output("original");
    Package original(bytes);
    auto path = tmp.filePath("charts.xlsx");
    writeBytes(path, bytes);
    auto sheet = original.part("xl/worksheets/sheet1.xml");
    auto types = original.part("[Content_Types].xml");
    sheet.replace("</worksheet>", R"xml(<drawing xmlns:r="http://schemas.openxmlformats.org/officeDocument/2006/relationships" r:id="rId1"/></worksheet>)xml");
    types.replace("</Types>", R"xml(<Override PartName="/xl/drawings/drawing1.xml" ContentType="application/vnd.openxmlformats-officedocument.drawing+xml"/></Types>)xml");
    QMap<QByteArray, QByteArray> files;
    files["xl/worksheets/sheet1.xml"] = sheet;
    const QByteArray rels = R"xml(<Relationships xmlns="http://schemas.openxmlformats.org/package/2006/relationships">)xml";
    files["xl/worksheets/_rels/sheet1.xml.rels"] = rels +
        R"xml(<Relationship Type="http://schemas.openxmlformats.org/officeDocument/2006/relationships/drawing" Target="../drawings/drawing1.xml" Id="rId1"/></Relationships>)xml";
    QByteArray links = rels;
    QByteArray drawing = R"xml(<wsDr xmlns="http://schemas.openxmlformats.org/drawingml/2006/spreadsheetDrawing"
        xmlns:a="http://schemas.openxmlformats.org/drawingml/2006/main"
        xmlns:r="http://schemas.openxmlformats.org/officeDocument/2006/relationships"
        xmlns:c="http://schemas.openxmlformats.org/drawingml/2006/chart">)xml";
    for (int i = 1; i <= 5; ++i) {
        const auto id = QByteArray::number(i);
        auto file = "xl/charts/chart" + id + ".xml";
        QByteArray type = R"xml(<Override PartName="/xl/charts/chartN.xml" ContentType="application/vnd.openxmlformats-officedocument.drawingml.chart+xml"/></Types>)xml";
        types.replace("</Types>", type.replace("chartN", "chart" + id));
        QByteArray link = R"xml(<Relationship Type="http://schemas.openxmlformats.org/officeDocument/2006/relationships/chart" Target="/xl/charts/chartN.xml" Id="rIdN"/>)xml";
        links += link.replace("chartN", "chart" + id).replace("rIdN", "rId" + id);
        QByteArray anchor = R"xml(<oneCellAnchor>
          <from><col>3</col><colOff>0</colOff><row>#row</row><rowOff>0</rowOff></from>
          <ext cx="5400000" cy="2700000"/>
          <graphicFrame><nvGraphicFramePr><cNvPr id="#id" name="Chart #id"/><cNvGraphicFramePr/></nvGraphicFramePr>
          <xfrm/><a:graphic><a:graphicData uri="http://schemas.openxmlformats.org/drawingml/2006/chart">
          <c:chart r:id="rId#id"/></a:graphicData></a:graphic></graphicFrame><clientData/></oneCellAnchor>)xml";
        drawing += anchor.replace("#row", QByteArray::number(16 * (i - 1))).replace("#id", id);
        QByteArray chart = R"xml(<chartSpace xmlns="http://schemas.openxmlformats.org/drawingml/2006/chart"
            xmlns:a="http://schemas.openxmlformats.org/drawingml/2006/main"><chart>
            <title><tx><rich><a:bodyPr/><a:p><a:r><a:t>Заказы по месяцам</a:t></a:r></a:p></rich></tx></title>
            <plotArea>)xml";
        if (i == 5) {
            files[file] = chart + R"xml(
              <scatterChart><scatterStyle val="lineMarker"/><ser><idx val="0"/><order val="0"/>
                <tx><v>Показания</v></tx>
                <spPr><a:ln w="28575"><a:solidFill><a:srgbClr val="4472C4"/></a:solidFill></a:ln></spPr>
                <marker><symbol val="diamond"/><size val="8"/></marker>
                <xVal><numLit><ptCount val="4"/><pt idx="0"><v>0</v></pt><pt idx="1"><v>1</v></pt>
                    <pt idx="2"><v>3</v></pt><pt idx="3"><v>10</v></pt></numLit></xVal>
                <yVal><numLit><ptCount val="4"/><pt idx="0"><v>1</v></pt><pt idx="1"><v>3</v></pt>
                    <pt idx="3"><v>7</v></pt></numLit></yVal></ser>
                <ser><idx val="1"/><order val="1"/><tx><v>План</v></tx>
                <spPr><a:ln><a:noFill/></a:ln></spPr><marker><symbol val="square"/></marker>
                <xVal><numRef><f>'Данные'!$B$2:$B$4</f></numRef></xVal>
                <yVal><numRef><f>'Данные'!$C$2:$C$4</f></numRef></yVal></ser>
                <axId val="1"/><axId val="2"/></scatterChart>
              <valAx><axId val="2"/><scaling><min val="-2"/><max val="8"/></scaling><axPos val="l"/>
                <title><tx><rich><a:p><a:r><a:t>Высота</a:t></a:r></a:p></rich></tx></title><crossAx val="1"/></valAx>
              <valAx><axId val="1"/><scaling><min val="0"/><max val="10"/></scaling><axPos val="b"/>
                <title><tx><rich><a:p><a:r><a:t>Время</a:t></a:r></a:p></rich></tx></title><crossAx val="2"/></valAx>
            </plotArea></chart></chartSpace>)xml";
            continue;
        }
        bool pie = i == 3, line = i == 2;
        if (pie)
            chart += "<pieChart>";
        else if (line)
            chart += R"xml(<lineChart><grouping val="standard"/>)xml";
        else
            chart += i == 1 ? R"xml(<barChart><barDir val="col"/><grouping val="clustered"/>)xml"
                            : R"xml(<barChart><barDir val="bar"/><grouping val="clustered"/>)xml";
        for (int j = 0; j < (pie ? 1 : 2); ++j) {
            QByteArray series = R"xml(<ser><idx val="#index"/><order val="#index"/>
              <tx><strRef><f>'Данные'!#col1</f></strRef></tx>
              <cat><strRef><f>'Данные'!$A$2:$A$4</f></strRef></cat>
              <val><numRef><f>'Данные'!$#col$2:$#col$4</f><numCache><formatCode>General</formatCode>
              <ptCount val="3"/><pt idx="0"><v>99</v></pt><pt idx="2"><v>88</v></pt></numCache></numRef></val></ser>)xml";
            if (i == 4 && j == 1)
                series.replace("'Данные'!$#col$2:$#col$4", "UnavailableName");
            chart += series.replace("#index", QByteArray::number(j)).replace("#col", j ? "C" : "B");
        }
        if (pie)
            chart += "</pieChart>";
        else {
            chart += R"xml(<axId val="10"/><axId val="100"/>)xml";
            chart += line ? "</lineChart>" : "</barChart>";
            chart += R"xml(<catAx><axId val="10"/><scaling/><axPos val="b"/>
                <title><tx><rich><a:bodyPr/><a:p><a:r><a:t>Месяц</a:t></a:r></a:p></rich></tx></title>
                <crossAx val="100"/></catAx><valAx><axId val="100"/><scaling/><axPos val="l"/>
                <title><tx><rich><a:bodyPr/><a:p><a:r><a:t>Заказы</a:t></a:r></a:p></rich></tx></title>
                <crossAx val="10"/></valAx>)xml";
        }
        files[file] = chart + "</plotArea></chart></chartSpace>";
    }
    files["xl/drawings/drawing1.xml"] = drawing + "</wsDr>";
    files["xl/drawings/_rels/drawing1.xml.rels"] = links + "</Relationships>";
    files["[Content_Types].xml"] = types;
    auto archive = zip_open(QFile::encodeName(path).constData(), 0, nullptr);
    REQUIRE(archive);
    for (auto iter = files.cbegin(); iter != files.cend(); ++iter) {
        auto src = zip_source_buffer(archive, iter.value().constData(), iter.value().size(), 0);
        REQUIRE(src && zip_file_add(archive, iter.key().constData(), src, ZIP_FL_OVERWRITE) >= 0);
    }
    REQUIRE(zip_close(archive) == 0);
    book.open(path, "xlsx");
    REQUIRE(SheetCharts::read(book, "Данные").isEmpty());
    auto charts = SheetCharts::read(book, "Отчёт");
    REQUIRE(charts.size() == 5 && charts[0].type == Chart::Column && charts[1].type == Chart::Line);
    REQUIRE(charts[2].type == Chart::Pie && charts[3].type == Chart::Bar && charts[3].cached);
    REQUIRE(charts[0].categoriesTitle == "Месяц" && charts[0].valuesTitle == "Заказы");
    REQUIRE(charts[0].series.size() == 2 && charts[0].series[1].name == "План");
    REQUIRE(charts[0].series[1].values[1] == -3 && charts[3].series[1].values[0] == 99);
    REQUIRE(qIsNaN(charts[3].series[1].values[1]) && charts[3].series[1].values[2] == 88);
    for (const auto &chart : charts) {
        REQUIRE(chart.title == "Заказы по месяцам" && chart.problem.isEmpty());
        if (chart.type == Chart::Scatter) {
            REQUIRE(chart.categoriesTitle == "Время" && chart.valuesTitle == "Высота");
            REQUIRE(chart.xAxis.minimum == 0 && chart.yAxis.minimum == -2);
            REQUIRE(chart.count() == 4 && chart.series.size() == 2);
            const auto &s = chart.series.first();
            REQUIRE(s.marker == "diamond" && s.connected && s.lineWidth == 3);
            REQUIRE(s.xValues[1] == 1 && s.xValues[3] == 10 && qIsNaN(s.values[2]));
            REQUIRE(!chart.series.last().connected && chart.series.last().marker == "square");
            REQUIRE(chart.series.last().xValues[0] == 3 && chart.series.last().values[1] == -3);
            QImage image(800, 480, QImage::Format_RGB32);
            QPainter painter(&image);
            paint(painter, image.rect(), chart);
            painter.end();
            auto blue = [&](int x, int y) {
                for (int dx = -3; dx <= 3; ++dx)
                    for (int dy = -3; dy <= 3; ++dy)
                        if (image.pixelColor(x + dx, y + dy) == QColor("#4472C4"))
                            return true;
                return false;
            };
            // X=1 lies one tenth along the axis. Gaps must break the line.
            REQUIRE(blue(145, 236) && blue(121, 271) && blue(568, 97));
            REQUIRE(!blue(356, 166));
            // Very different exponents must not squeeze the smaller axis
            // into one point. Reverse X without changing the order of pairs.
            auto scaled = chart;
            scaled.series.resize(1);
            scaled.xAxis = {0, 1.e-200, 1.e-201, true};
            scaled.yAxis = {-2.e200, 8.e200, 2.e200, false};
            for (double &x : scaled.series[0].xValues)
                x *= 1.e-201;
            for (double &y : scaled.series[0].values)
                y *= 1.e200;
            QPainter second(&image);
            paint(second, image.rect(), scaled);
            second.end();
            REQUIRE(blue(521, 236) && blue(545, 271) && blue(98, 97));
            REQUIRE(!blue(145, 236));
            continue;
        }
        REQUIRE(chart.count() == 3 && chart.label(1) == "Июнь" && chart.series[0].values[0] == 3);
        checkChartPainting(chart);
    }
    edit["at"] = "B2";
    edit["values"] = Array{Array{17}};
    book.request({{"op", "excel"}, {"edits", Array{edit}}});
    REQUIRE(SheetCharts::read(book, "Отчёт").first().series.first().values.first() == 17);
    auto saved = tmp.filePath("after.xlsx");
    book.save(saved);
    book.open(saved, "xlsx");
    auto after = SheetCharts::read(book, "Отчёт");
    REQUIRE(after.size() == 5 && after[2].series[0].values.first() == 17);
    REQUIRE(after.last().type == Chart::Scatter && after.last().series[1].xValues.first() == 17);
    qInfo() << "Embedded charts, labels, sparse caches, current cross-sheet data and reopen OK";
}

static void checkScatterViewer() {
    auto dialog = QApplication::activeModalWidget();
    REQUIRE(dialog && dialog->objectName() == "chartViewer");
    auto data = dialog->findChild<QTableView *>("chartValues");
    auto tabs = dialog->findChild<QTabWidget *>();
    REQUIRE(data && tabs && tabs->currentIndex() == 0);
    REQUIRE(dialog->grab().save("green-scatter.png"));
    tabs->setCurrentIndex(1);
    auto table = data->model();
    REQUIRE(table->columnCount() == 2 && table->rowCount() == 2);
    REQUIRE(table->headerData(0, Qt::Horizontal).toString().endsWith("X"));
    REQUIRE(table->index(0, 0).data().toString() == "0" && table->index(1, 0).data().toString() == "1");
    REQUIRE(table->index(0, 1).data().toString() == "0,5" && table->index(1, 1).data().toString() == "1,5");
    dialog->close();
}
