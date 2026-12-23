#include "../common/template_test.h"
#include "../common/ribbon_test.h"
#include <QTest>
#include "format.h"
#define REQUIRE(expr)                                                                                        \
    do {                                                                                                     \
        if (!(expr))                                                                                         \
            qFatal("Failed: %s (%d)", #expr, __LINE__);                                                      \
    } while (false)

#include "sort_test.h"
#include "structure_test.h"
#include "quick_edit_test.h"
#include "picture_test.h"
#include "function_test.h"
#include "data_tools_test.h"
#include "border_test.h"
#include "excel_table_test.h"
#include "conditional_test.h"
#include "validation_test.h"
#include "chart_test.h"

static void checkNumberFormats() {
    using NumberFormat::display;
    using NumberFormat::parseInput;
    const Obj date{{"number_format", 14}}, time{{"number_format", 21}}, elapsed{{"number_format", 46}};
    const Obj iso{{"number_format_code", "yyyy-mm-dd hh:mm:ss"}};
    REQUIRE(display(59, date, false) == "28.02.1900");
    REQUIRE(display(60, date, false) == "29.02.1900");
    REQUIRE(display(61, date, false) == "01.03.1900");
    REQUIRE(display(40729, date, false) == "05.07.2011");
    REQUIRE(display(39267, date, true) == "05.07.2011");
    REQUIRE(display(0, date, true) == "01.01.1904");
    REQUIRE(display(39267.5, iso, true) == "2011-07-05 12:00:00");
    REQUIRE(display(0.75, time, false) == "18:00:00");
    REQUIRE(display(1.5, elapsed, false) == "36:00:00");
    REQUIRE(parseInput("29.02.1900", date, false).toDouble() == 60);
    REQUIRE(parseInput("05.07.2011 12:00:00", iso, false).toDouble() == 40729.5);
    REQUIRE(parseInput("2011-07-05", date, true).toDouble() == 39267);
    REQUIRE(parseInput("36:00:00", elapsed, false).toDouble() == 1.5);
    REQUIRE(parseInput("31.02.2024", date, false).isUndefined());
    REQUIRE(parseInput("23:60", time, false).isUndefined());
    REQUIRE(parseInput("12,5 %", {{"number_format", 10}}, false).toDouble() == .125);
    REQUIRE(display(2.5, {{"number_format", 12}}, false) == "2 1/2");
    REQUIRE(display(1. / 16., {{"number_format", 13}}, false) == "1/16");
    REQUIRE(display(.125, {{"number_format", 10}}, false) == "12,50 %");
    REQUIRE(display(12, {{"number_format_code", "00000"}}, false) == "00012");
    const Obj units{{"number_format_code", "0.00 \"кг\";[Red](0.0);\"нет\""}};
    REQUIRE(display(2, units, false) == "2,00 кг");
    REQUIRE(display(-2, units, false) == "(2,0)");
    REQUIRE(display(0, units, false) == "нет");
    REQUIRE(display(23, {{"number_format_code", "[>100]0;0"}}, false) == "23");
}

class GreenTest {
public:
    static void run(Green &win, const QString &examples) {
        checkNumberFormats();
        checkConditionalFormats();
        checkSheetCharts();
        checkChartEditing();
        QTemporaryDir tmp;
        REQUIRE(tmp.isValid());
        auto file = tmp.filePath("Заказы.xlsx");
        win.start({});
        win.resize(1240, 820);
        checkRibbonGeometry(win);
        checkTemplate(win);
        const Obj chartFirst{{"sheets", Array{"Chart1", "Sheet1"}}, {"chart_sheets", Array{"Chart1"}}};
        REQUIRE(Green::firstWorksheet(chartFirst) == "Sheet1");
        const auto extra = qEnvironmentVariable("RUSTY_TEST_TABLES");
        if (!extra.isEmpty()) {
            REQUIRE(win.openFile(QDir(extra).filePath("SimpleScatterChart.xlsx")));
            REQUIRE(win.info["chart_sheets"].toArray().contains("Chart1"));
            REQUIRE(win.sheets->count() == 2 && win.sheets->tabData(1) == "Chart1");
            REQUIRE(win.cells->sheet.name == "Sheet1" && !win.sheets->tabIcon(1).isNull());
            win.worker.run([](Engine &engine) {
                for (const auto &name : {"Chart1", "Sheet1"}) {
                    const auto charts = SheetCharts::read(engine, name);
                    REQUIRE(charts.size() == 1 && charts[0].type == SheetCharts::Chart::Scatter);
                    REQUIRE(charts[0].problem.isEmpty() && !charts[0].cached && charts[0].series.size() == 1);
                    const auto &s = charts[0].series.first();
                    REQUIRE(!s.connected && s.marker == "circle" && s.markerColor.isValid());
                    REQUIRE(s.values == QVector<double>({.5, 1.5}) && s.xValues == QVector<double>({0, 1}));
                }
            });
            win.grid->setCurrentIndex(win.cells->index(1, 1));
            QTimer::singleShot(90, &win, checkScatterViewer);
            win.sheets->setCurrentIndex(1);
            REQUIRE(win.sheets->currentIndex() == 0 && win.cells->sheet.name == "Sheet1");
            REQUIRE(win.grid->currentIndex() == win.cells->index(1, 1));
            qInfo("Apache POI scatter chart, chartsheet and worksheet selection OK");
        }
        GreenExcelTableTest::run(win, tmp, examples);
        GreenBordersTest::run(win, tmp);
        GreenPictureTest::run(win, tmp);
        GreenQuickEditTest::run(win, tmp);
        GreenFunctionsTest::run(win, tmp);
        GreenDataTest::run(win,tmp);
        GreenStructureTest::run(win, tmp);
        checkValidationLists(win, win.grid, win.cells);
        QTest::qWait(150);
        auto grid = win.grid;
        auto model = win.cells;
        REQUIRE(position("XFD1048576") == QPoint(Columns - 1, Rows - 1));
        REQUIRE(address(Rows - 1, Columns - 1) == "XFD1048576");
        REQUIRE(position("XFE1").x() < 0);
        REQUIRE(parseValue("0,35").toDouble() == 0.35);
        auto expr = [](QString s) { return parseValue(s).toObject()["formula"].toString(); };
        REQUIRE(expr("=сумм(A1:A5;2,25)") == "=SUM(A1:A5,2.25)");
        REQUIRE(expr("=ЕСЛИ(И(A1>1,5;B1<3);ИСТИНА;ЛОЖЬ)") == "=IF(AND(A1>1.5,B1<3),TRUE,FALSE)");
        REQUIRE(expr("=SUM(1,2,3)") == "=SUM(1,2,3)");
        REQUIRE(expr("=1,25*B1") == "=1.25*B1");
        REQUIRE(expr(R"(=СЦЕПИТЬ("СУММ;1,5";A1))") == R"(=CONCATENATE("СУММ;1,5",A1))");
        REQUIRE(expr("=СУММ(Таблица[Сумма;руб];'И;ЛИ'!A1)") == "=SUM(Таблица[Сумма;руб],'И;ЛИ'!A1)");
        REQUIRE(expr("=ПРОСМОТРХ(1,5;A1:A5;B1:B5)") == "=_xlfn.XLOOKUP(1.5,A1:A5,B1:B5)");
        REQUIRE(expr("=XLOOKUP(1,A1:A5,B1:B5,2,1)") == "=_xlfn.XLOOKUP(1,A1:A5,B1:B5,2,1)");
        REQUIRE(expr("=_xlfn.LET(x,7,x*2)") == "=_xlfn.LET(x,7,x*2)");
        REQUIRE(expr("=ЕСЛИМН(A1>1;ЮНИСИМВ(1071);ИСТИНА;СУММКВ(A1:A5))") ==
                "=_xlfn.IFS(A1>1,_xlfn.UNICHAR(1071),TRUE,SUMSQ(A1:A5))");
        REQUIRE(expr("=ПРОСМОТРX!A1+МОПРЕД(B1:C2)") == "=ПРОСМОТРX!A1+MDETERM(B1:C2)");
        REQUIRE(parseValue("0012").isString());
        REQUIRE(parseValue("'=A1").toString() == "=A1");
        REQUIRE(model->cell(Rows - 1, Columns - 1)["value"].isNull());
        auto a1 = model->index(0, 0), b1 = model->index(0, 1);
        QTest::keyClicks(grid, "9");
        REQUIRE(grid->editing());
        REQUIRE(win.commitPending());
        REQUIRE(a1.data().toString() == "9");
        QTest::keyClick(grid, Qt::Key_Delete);
        REQUIRE(a1.data().toString().isEmpty());
        QApplication::clipboard()->setText("10\t=A1*5\n20\t=A2*5");
        win.paste();
        REQUIRE(win.modified);
        REQUIRE(b1.data().toString() == "50");
        win.jump(Qt::Key_Right, false);
        REQUIRE(grid->currentIndex() == b1);
        win.jump(Qt::Key_Down, true);
        REQUIRE(grid->currentIndex() == model->index(1, 1));
        REQUIRE(win.selection().height() == 2);
        win.jump(Qt::Key_Home, false);
        REQUIRE(grid->currentIndex() == a1);
        win.jump(Qt::Key_End, false);
        REQUIRE(grid->currentIndex() == model->index(1, 1));
        QTest::keyClick(grid, Qt::Key_F, Qt::ControlModifier);
        REQUIRE(win.findTerm->hasFocus());
        win.includeFormulas->setChecked(true);
        win.findTerm->setText("*5");
        win.findCell(false);
        REQUIRE(grid->currentIndex() == b1);
        win.findCell(true);
        REQUIRE(grid->currentIndex() == model->index(1, 1));
        QTest::keyClick(win.findTerm, Qt::Key_Escape);
        REQUIRE(win.findBar->isHidden());
        // Entry started in a cell and continued in the formula bar.
        auto target = model->index(4, 3);
        grid->setCurrentIndex(target);
        auto pick = [&](QModelIndex from, QModelIndex to, Qt::KeyboardModifiers mod = Qt::NoModifier) {
            auto a = grid->visualRect(from).center(), b = grid->visualRect(to).center();
            QTest::mousePress(grid->viewport(), Qt::LeftButton, mod, a);
            QTest::mouseMove(grid->viewport(), b);
            QTest::mouseRelease(grid->viewport(), Qt::LeftButton, mod, b);
            QTest::qWait(10);
            REQUIRE(grid->currentIndex() == target);
            REQUIRE(win.formula->hasFocus());
        };
        QTest::keyClicks(grid, "=");
        REQUIRE(win.formulaPending);
        QTest::keyClicks(win.formula, "SUM(");
        pick(model->index(1, 0), a1);
        REQUIRE(win.formula->text() == "=SUM(A1:A2");
        pick(b1, model->index(1, 1), Qt::ControlModifier);
        REQUIRE(win.formula->text() == "=SUM(A1:A2,B1:B2");
        QTest::keyClick(win.formula, Qt::Key_F4);
        REQUIRE(win.formula->text() == "=SUM(A1:A2,$B$1:$B$2");
        QTest::keyClicks(win.formula, ")");
        QTest::keyClick(win.formula, Qt::Key_Return);
        REQUIRE(target.data().toString() == "180");
        QTest::keyClick(grid, Qt::Key_F2);
        win.formula->setSelection(5, 5);
        pick(b1, b1);
        REQUIRE(win.formula->text() == "=SUM(B1,$B$1:$B$2)");
        QTest::keyClick(win.formula, Qt::Key_Escape);
        REQUIRE(target.data().toString() == "180");
        win.formula->setFocus();
        win.formula->selectAll();
        QTest::keyClicks(win.formula, "=");
        pick(a1, a1);
        QTest::keyClicks(win.formula, "+");
        pick(b1, b1);
        REQUIRE(win.formula->text() == "=A1+B1");
        QTest::keyClick(win.formula, Qt::Key_Return);
        REQUIRE(target.data().toString() == "60");
        grid->setCurrentIndex(a1);
        REQUIRE(model->setData(a1, "12", Qt::EditRole));
        REQUIRE(b1.data().toString() == "60");
        win.history(false);
        REQUIRE(b1.data().toString() == "50");
        win.history(true);
        REQUIRE(b1.data().toString() == "60");
        win.bold->click();
        REQUIRE(a1.data(Qt::FontRole).value<QFont>().bold());
        win.change({{"op", "add_sheet"}, {"name", "Сводка"}}, "Сводка");
        REQUIRE(win.sheets->count() == 2);
        REQUIRE(win.cells->sheet.name == "Сводка");
        win.formula->setFocus();
        QTest::keyClicks(win.formula, "=2*4");
        QTest::keyClick(win.formula, Qt::Key_Return);
        REQUIRE(a1.data().toString() == "8");
        grid->setCurrentIndex(target);
        QTest::keyClick(grid, Qt::Key_F2);
        QTest::keyClicks(win.formula, "=SUM(");
        QTest::mouseClick(win.sheets, Qt::LeftButton, Qt::NoModifier, win.sheets->tabRect(0).center());
        QTest::qWait(50);
        REQUIRE(win.formulaPending);
        REQUIRE(win.sheets->currentIndex() == 0);
        auto viewport = grid->viewport();
        QTest::mousePress(viewport, Qt::LeftButton, Qt::NoModifier, grid->visualRect(a1).center());
        QTest::mouseRelease(viewport, Qt::LeftButton, Qt::NoModifier,
                            grid->visualRect(model->index(1, 0)).center());
        REQUIRE(win.formula->text() == "=SUM('Лист1'!A1:A2");
        QTest::keyClicks(win.formula, ")");
        QTest::keyClick(win.formula, Qt::Key_Return);
        REQUIRE(win.sheets->currentIndex() == 1);
        REQUIRE(grid->currentIndex() == target);
        REQUIRE(target.data().toString() == "32");
        win.renameSheet("Лист1", "Смета июля");
        REQUIRE(win.sheets->tabData(0).toString() == "Смета июля");
        REQUIRE(win.sheets->currentIndex() == 1);
        REQUIRE(target.data(Qt::EditRole).toString().contains("'Смета июля'!A1:A2"));
        REQUIRE(target.data().toString() == "32");
        win.renameSheet("Сводка", "Общий итог");
        REQUIRE(win.cells->sheet.name == "Общий итог");
        REQUIRE(grid->currentIndex() == target);
        win.history(false);
        REQUIRE(win.cells->sheet.name == "Сводка");
        REQUIRE(grid->currentIndex() == target);
        win.history(false);
        REQUIRE(target.data(Qt::EditRole).toString().contains("Лист1"));
        REQUIRE(target.data().toString() == "32");
        if (qEnvironmentVariableIntValue("RUSTY_TEST_OFFICE") == 1) {
            const auto pdf = tmp.filePath("Книга.pdf");
            auto checkNative = [&] {
                bool native = false;
                try {
                    win.worker.run([](Engine &e) { e.output("pdf"); });
                } catch (const QString &error) {
                    native = error.contains("workbook printing requires");
                }
                REQUIRE(native);
            };
            win.renderWorkbook([&] {
                win.worker.run([](Engine &e) {
                    REQUIRE(e.request({{"op", "pages"}}).toInt() > 0);
                    REQUIRE(e.output("png", 0).startsWith("\x89PNG"));
                });
                win.savePdf(pdf);
            });
            QFile result(pdf);
            REQUIRE(result.open(QIODevice::ReadOnly));
            REQUIRE(result.read(5) == "%PDF-");
            checkNative();
            bool failed = false;
            try {
                win.renderWorkbook([] { throw QString("test export failure"); });
            } catch (const QString &error) {
                failed = error == "test export failure";
            }
            REQUIRE(failed);
            checkNative();
            REQUIRE(target.data().toString() == "32");
        }
        win.sheets->setCurrentIndex(0);
        REQUIRE(b1.data().toString() == "60");
        REQUIRE(win.saveFile(file));
        REQUIRE(!win.modified);
        REQUIRE(win.openFile(file));
        REQUIRE(a1.data(Qt::FontRole).value<QFont>().bold());
        REQUIRE(b1.data(Qt::EditRole).toString() == "=A1*5");
        grid->setCurrentIndex(a1);
        win.style("horizontal", "center");
        win.copy();
        auto c1 = model->index(0, 2), d1 = model->index(0, 3);
        grid->setCurrentIndex(c1);
        win.paste();
        REQUIRE(c1.data().toString() == "12");
        REQUIRE(c1.data(Qt::FontRole).value<QFont>().bold());
        REQUIRE(c1.data(Qt::TextAlignmentRole).toInt() & Qt::AlignHCenter);
        grid->setCurrentIndex(d1);
        win.paste("values");
        REQUIRE(d1.data().toString() == "12");
        REQUIRE(!d1.data(Qt::FontRole).value<QFont>().bold());
        win.paste("formats");
        REQUIRE(d1.data(Qt::FontRole).value<QFont>().bold());
        grid->setCurrentIndex(b1);
        win.copy();
        grid->setCurrentIndex(c1);
        win.paste();
        REQUIRE(c1.data(Qt::EditRole).toString() == "=B1*5");
        REQUIRE(c1.data().toString() == "300");
        win.showFormulas->click();
        REQUIRE(c1.data().toString() == "=B1*5");
        win.showFormulas->click();
        REQUIRE(c1.data().toString() == "300");
        auto selectRange = [&](QString range) {
            win.location->setText(range);
            win.goTo();
        };
        auto c2 = model->index(1, 2), c3 = model->index(2, 2);
        selectRange("C1:C3");
        REQUIRE(win.selection().height() == 3);
        QTest::keyClick(grid, Qt::Key_D, Qt::ControlModifier);
        REQUIRE(c2.data(Qt::EditRole).toString() == "=B2*5");
        REQUIRE(c2.data().toString() == "500");
        REQUIRE(c3.data(Qt::EditRole).toString() == "=B3*5");
        win.history(false);
        REQUIRE(c2.data().toString().isEmpty());
        REQUIRE(c3.data().toString().isEmpty());
        selectRange("C1:D1");
        QTest::keyClick(grid, Qt::Key_R, Qt::ControlModifier);
        REQUIRE(d1.data(Qt::EditRole).toString() == "=C1*5");
        win.history(false);
        REQUIRE(d1.data().toString() == "12");
        selectRange("C1");
        auto handle = grid->visualRect(c1).bottomRight() - QPoint(1, 1);
        QTest::mousePress(viewport, Qt::LeftButton, Qt::NoModifier, handle);
        QTest::mouseRelease(viewport, Qt::LeftButton, Qt::NoModifier, grid->visualRect(c3).center());
        REQUIRE(c2.data().toString() == "500");
        REQUIRE(c3.data(Qt::EditRole).toString() == "=B3*5");
        win.history(false);
        selectRange("C2:C3");
        win.paste();
        REQUIRE(c2.data().toString() == "500");
        REQUIRE(c3.data(Qt::EditRole).toString() == "=B3*5");
        win.history(false);
        selectRange("C1");
        QTest::keyClick(grid, Qt::Key_PageDown, Qt::ControlModifier);
        REQUIRE(win.sheets->currentIndex() == 1);
        QTest::keyClick(grid, Qt::Key_PageUp, Qt::ControlModifier);
        REQUIRE(win.sheets->currentIndex() == 0);
        REQUIRE(grid->currentIndex() == c1);
        win.paste("values");
        REQUIRE(c1.data(Qt::EditRole).toString() == "60");
        win.paste("input");
        REQUIRE(c1.data(Qt::EditRole).toString() == "=A1*5");
        QApplication::clipboard()->setText("001\t=9+9");
        win.paste("values");
        REQUIRE(c1.data().toString() == "001");
        REQUIRE(d1.data().toString() == "=9+9");
        win.layoutCommand(
            {{"action", "page_setup"},
             {"setup", Obj{{"paper", "a3"}, {"orientation", "landscape"}, {"grid_lines", true}}}});
        win.toggleBreak(true);
        win.toggleBreak(false);
        REQUIRE(win.saveFile(file));
        REQUIRE(win.openFile(file));
        auto print = model->sheet.layout["print"].toObject();
        REQUIRE(print["orientation"] == "landscape");
        REQUIRE(print["grid_lines"].toBool());
        REQUIRE(print["rows"].toArray() == Array{1});
        REQUIRE(print["columns"].toArray() == Array{3});
        win.toggleBreak(true);
        REQUIRE(model->sheet.layout["print"].toObject()["rows"].toArray().isEmpty());
        REQUIRE(win.sheets->count() == 2);
        grid->setCurrentIndex(a1);
        grid->selectionModel()->select(QItemSelection(a1, model->index(1, 0)),
                                       QItemSelectionModel::ClearAndSelect);
        win.aggregate("SUM");
        REQUIRE(model->index(2, 0).data().toString() == "32");
        REQUIRE(win.saveFile(file));
        Engine engine;
        engine.open({}, "xlsx");
        engine.request({{"op", "add_sheet"}, {"name", "Заказы"}});
        for (QString path : {"excel.json", "layout.json"}) {
            QFile input(examples + "/" + path);
            REQUIRE(input.open(QIODevice::ReadOnly));
            engine.request(QJsonDocument::fromJson(input.readAll()).object());
        }
        auto sample = tmp.filePath("Отчёт по заказам.xlsx");
        engine.save(sample);
        REQUIRE(win.openFile(sample));
        win.sheets->setCurrentIndex(1);
        auto d4 = model->index(3, 3);
        REQUIRE(model->cell(3, 3)["value"].toDouble() == 6360.);
        REQUIRE(model->sheet.format(0, 0)["fill"] == "174860");
        REQUIRE(model->sheet.layout["pane"].toObject()["state"] == "frozen");
        const auto corner = grid->visualRect(a1);
        grid->horizontalScrollBar()->setValue(8);
        grid->verticalScrollBar()->setValue(45);
        QTest::qWait(50);
        REQUIRE(grid->visualRect(a1) == corner);
        REQUIRE(grid->indexAt(corner.center()) == a1);
        auto fixedRow = grid->indexAt({corner.right() + 40, corner.center().y()});
        auto fixedColumn = grid->indexAt({corner.center().x(), corner.bottom() + 30});
        REQUIRE(fixedRow.row() == 0 && fixedRow.column() >= 8);
        REQUIRE(fixedColumn.column() == 0 && fixedColumn.row() >= 45);
        QTest::mouseClick(viewport, Qt::LeftButton, Qt::NoModifier, grid->visualRect(fixedColumn).center());
        REQUIRE(grid->currentIndex() == fixedColumn);
        REQUIRE(grid->selectionModel()->isSelected(fixedColumn));
        REQUIRE(grid->horizontalScrollBar()->value() > 0);
        REQUIRE(model->setData(fixedColumn, "345", Qt::EditRole));
        REQUIRE(fixedColumn.data().toString() == "345");
        win.history(false);
        REQUIRE(fixedColumn.data().toString().isEmpty());
        grid->horizontalScrollBar()->setValue(0);
        grid->verticalScrollBar()->setValue(0);
        grid->setCurrentIndex(d4);
        win.freeze(0, 0);
        grid->verticalScrollBar()->setValue(45);
        REQUIRE(grid->indexAt(corner.center()).row() >= 45);
        grid->verticalScrollBar()->setValue(0);
        win.freeze(2, 1);
        REQUIRE(model->sheet.layout["pane"].toObject()["rows"].toString() == "2");
        win.history(false);
        win.history(false);
        REQUIRE(model->sheet.layout["pane"].toObject()["rows"].toString() == "1");
        grid->setCurrentIndex(d4);
        REQUIRE(win.formula->text() == "=SUM(D2:D3)");
        QTest::qWait(250);
        REQUIRE(win.grab().save("green.png"));
        target = model->index(5, 3);
        grid->setCurrentIndex(target);
        QTest::keyClicks(grid, "=");
        QTest::keyClicks(win.formula, "SUM(");
        pick(model->index(1, 1), model->index(2, 1));
        pick(model->index(1, 3), model->index(2, 3), Qt::ControlModifier);
        QTest::keyClicks(win.formula, ")");
        QTest::qWait(250);
        REQUIRE(win.grab().save("references.png"));
        QTest::keyClick(win.formula, Qt::Key_Escape);
        REQUIRE(target.data().toString().isEmpty());
        grid->setCurrentIndex(a1);
        QTest::keyClick(grid, Qt::Key_F, Qt::ControlModifier | Qt::ShiftModifier);
        REQUIRE(win.family->hasFocus());
        QTest::keyClicks(win.family->lineEdit(), "mono");
        QTest::qWait(100);
        auto completer = win.family->completer();
        REQUIRE(completer->completionCount() > 0);
        REQUIRE(completer->currentCompletion().contains("mono", Qt::CaseInsensitive));
        QTest::keyClick(completer->popup(), Qt::Key_Down);
        QTest::keyClick(completer->popup(), Qt::Key_Return);
        QTest::qWait(80);
        REQUIRE(model->sheet.format(0, 0)["family"].toString().contains("mono", Qt::CaseInsensitive));
        grid->setCurrentIndex(a1);
        grid->selectionModel()->select(b1, QItemSelectionModel::Select);
        win.formatCells({{"bold", true}, {"fill", "D9F1DF"}}, false);
        REQUIRE(model->sheet.format(0, 1)["fill"] == "D9F1DF");
        REQUIRE(model->sheet.format(0, 0)["fill"] == "D9F1DF");
        grid->setCurrentIndex(model->index(7, 0));
        auto html = new QMimeData;
        html->setHtml("<table><tr><td bgcolor='#CCFFDD'><b>Сумма</b></td><td>12</td>"
                      "<td>=1+1</td></tr></table>");
        html->setText("Сумма\t12\t=1+1");
        QApplication::clipboard()->setMimeData(html);
        win.paste("source");
        REQUIRE(model->sheet.format(7, 0)["fill"].toString().toUpper() == "CCFFDD");
        REQUIRE(model->sheet.format(7, 0)["bold"].toBool());
        REQUIRE(model->cell(7, 1)["value"].isDouble());
        REQUIRE(model->cell(7, 2)["value"].toString() == "=1+1");
        win.findTerm->setText("сумма");
        win.includeFormulas->setChecked(false);
        win.exact->setChecked(true);
        // From A8 forward, wrap to the header in D1 before returning to A8.
        grid->setCurrentIndex(model->index(7, 0));
        win.findCell(false);
        REQUIRE(grid->currentIndex() == model->index(0, 3));
        win.findCell(false);
        REQUIRE(grid->currentIndex() == model->index(7, 0));
        grid->setCurrentIndex(model->index(8, 0));
        win.paste("values");
        REQUIRE(!model->sheet.format(8, 0)["bold"].toBool());
        REQUIRE(model->cell(8, 1)["value"].toString() == "12");
        auto when = model->index(9, 0);
        grid->setCurrentIndex(when);
        win.style("number_format_code", "yyyy-mm-dd hh:mm:ss");
        REQUIRE(model->setData(when, "05.07.2011 12:00", Qt::EditRole));
        REQUIRE(model->cell(9, 0)["value"].toDouble() == 40729.5);
        REQUIRE(when.data().toString() == "2011-07-05 12:00:00");
        win.style("italic", true);
        auto formatted = tmp.filePath("Календарь.xlsx");
        REQUIRE(win.saveFile(formatted));
        REQUIRE(win.openFile(formatted));
        win.sheets->setCurrentIndex(1);
        REQUIRE(when.data().toString() == "2011-07-05 12:00:00");
        REQUIRE(when.data(Qt::FontRole).value<QFont>().italic());
        grid->setCurrentIndex(when);
        win.style("number_format", 14);
        REQUIRE(when.data().toString() == "05.07.2011");
        win.style("number_format", 49);
        REQUIRE(model->setData(when, "00123", Qt::EditRole));
        REQUIRE(model->cell(9, 0)["value"].toString() == "00123");
        // Sparse replacement edits only literal text, even when a formula
        // displays the search term or the new text starts with '='.
        auto a12 = model->index(11, 0), d12 = model->index(11, 3);
        const QString catFormula = "=\"Кот\"";
        REQUIRE(win.write(11, 0, Array{Array{"Кот и кот", 42, Obj{{"formula", catFormula}}, "Кот", true},
                                       Array{"кот", "42", "Мимо", "Котик", "без изменений"}}));
        grid->setCurrentIndex(a12);
        grid->setFocus();
        QTest::keyClick(grid, Qt::Key_H, Qt::ControlModifier);
        REQUIRE(win.replaceBar->isVisible());
        REQUIRE(!win.includeFormulas->isVisible());
        win.findTerm->setText("кот");
        win.replaceTerm->setText("Пёс");
        win.exact->setChecked(false);
        win.matchCase->setChecked(false);
        win.replaceOne->click();
        REQUIRE(a12.data().toString() == "Пёс и Пёс");
        REQUIRE(grid->currentIndex() == d12);
        REQUIRE(d12.data().toString() == "Кот");
        win.history(false);
        REQUIRE(a12.data().toString() == "Кот и кот");
        win.replaceTerm->setText("=2+3");
        win.replaceAll->click();
        REQUIRE(a12.data().toString() == "=2+3 и =2+3");
        REQUIRE(model->cell(11, 1)["value"].toDouble() == 42);
        REQUIRE(model->cell(11, 2)["formula"].toString() == catFormula);
        REQUIRE(model->cell(11, 2)["value"].toString() == "Кот");
        REQUIRE(model->cell(11, 3)["formula"].isNull());
        REQUIRE(model->cell(11, 3)["value"].toString() == "=2+3");
        REQUIRE(model->cell(11, 4)["value"].toBool());
        REQUIRE(model->cell(12, 0)["value"].toString() == "=2+3");
        REQUIRE(model->cell(12, 3)["value"].toString() == "=2+3ик");
        REQUIRE(model->cell(12, 4)["value"].toString() == "без изменений");
        win.history(false);
        REQUIRE(a12.data().toString() == "Кот и кот");
        REQUIRE(d12.data().toString() == "Кот");
        REQUIRE(model->cell(12, 3)["value"].toString() == "Котик");
        win.findTerm->setText("Кот");
        win.matchCase->setChecked(true);
        win.exact->setChecked(true);
        win.replaceTerm->clear();
        win.replaceAll->click();
        REQUIRE(d12.data().toString().isEmpty());
        REQUIRE(a12.data().toString() == "Кот и кот");
        REQUIRE(model->cell(12, 0)["value"].toString() == "кот");
        REQUIRE(model->cell(11, 2)["formula"].toString() == catFormula);
        win.history(false);
        win.findTerm->setText("42");
        win.replaceTerm->setText("004");
        win.replaceAll->click();
        REQUIRE(model->cell(11, 1)["value"].toDouble() == 42);
        REQUIRE(model->cell(12, 1)["value"].toString() == "004");
        win.findTerm->setText("кот");
        win.matchCase->setChecked(false);
        win.exact->setChecked(false);
        win.replaceTerm->setText(QString(20000, 'X'));
        bool rejected = false;
        try {
            win.replaceCells(true);
        } catch (const QString &error) {
            rejected = error.contains("32 767");
        }
        REQUIRE(rejected);
        REQUIRE(a12.data().toString() == "Кот и кот");
        REQUIRE(d12.data().toString() == "Кот");
        win.history(false);
        REQUIRE(model->cell(12, 1)["value"].toString() == "42");
        // Non-A1 data block, blank cells, a pinned filter row, mixed text
        // case, two criteria, independent undo/redo and an XLSX round trip.
        win.findBar->hide();
        REQUIRE(win.saveFile(tmp.filePath("Поиск.xlsx")));
        REQUIRE(win.openFile({}));
        const auto normalInfo = win.info;
        auto pendingInfo = normalInfo;
        pendingInfo["requires_excel_recalc"] = true;
        win.updateInfo(pendingInfo);
        REQUIRE(!win.recalcNotice->isHidden());
        win.updateInfo(normalInfo);
        REQUIRE(win.recalcNotice->isHidden());
        REQUIRE(win.write(1, 1, Array{Array{"Город", "Количество", "Готово"},
                                      Array{"Ростов", 10, true},
                                      Array{"ростов", 20, false},
                                      Array{"Казань", 10, true},
                                      Array{QJsonValue(QJsonValue::Null), 10, false},
                                      Array{"Казань", 15, true}}));
        REQUIRE(win.write(8, 1, Array{Array{"Итог", 65}}));
        auto b2 = model->index(1, 1);
        auto c4 = model->index(3, 2);
        grid->setFocus();
        grid->selectionModel()->setCurrentIndex(c4, QItemSelectionModel::ClearAndSelect);
        REQUIRE(win.selection() == QItemSelectionRange(c4));
        qInfo() << "AutoFilter from C4 via Ctrl+Shift+L";
        QTest::keyClick(grid, Qt::Key_L, Qt::ControlModifier | Qt::ShiftModifier);
        REQUIRE(win.filterInfo()["range"] == "B2:D7");
        REQUIRE(grid->filterArea == QRect(1, 1, 3, 6));
        REQUIRE(win.toggleFilters->isChecked());
        REQUIRE(win.chooseValues->isEnabled());
        REQUIRE(!win.resetFilters->isEnabled());
        win.freeze(2, 0);
        grid->verticalScrollBar()->setValue(8);
        QTest::qWait(50);
        auto arrow = grid->filterButtonRect(1);
        REQUIRE(arrow.isValid() && grid->visualRect(b2).contains(arrow.center()));
        bool dialogOpened = false;
        QTimer filterTimer;
        QObject::connect(&filterTimer, &QTimer::timeout, &win, [&] {
            auto dialog = QApplication::activeModalWidget();
            if (!dialog || !dialog->windowTitle().startsWith("Фильтр"))
                return;
            filterTimer.stop();
            auto search = dialog->findChild<QLineEdit *>();
            auto list = dialog->findChild<QListWidget *>();
            auto buttons = dialog->findChild<QDialogButtonBox *>();
            REQUIRE(search && list && buttons && list->count() == 3);
            search->setText("рост");
            for (auto button : dialog->findChildren<QPushButton *>())
                if (button->text() == "Только найденные")
                    button->click();
            dialogOpened = true;
            buttons->button(QDialogButtonBox::Ok)->click();
        });
        filterTimer.start(20);
        QTest::mouseClick(grid->viewport(), Qt::LeftButton, Qt::NoModifier, arrow.center());
        REQUIRE(dialogOpened);
        REQUIRE(win.resetFilters->isEnabled());
        REQUIRE(grid->filteredColumns.contains(1));
        REQUIRE(!grid->isRowHidden(1) && !grid->isRowHidden(2) && !grid->isRowHidden(3));
        REQUIRE(grid->isRowHidden(4) && grid->isRowHidden(5) && grid->isRowHidden(6));
        REQUIRE(!grid->isRowHidden(8));
        auto conditions = win.filterInfo()["filters"].toArray();
        REQUIRE(conditions.size() == 1);
        REQUIRE(conditions.first().toObject()["column"].toInt() == 2);
        conditions.append(Obj{{"column", 3}, {"values", Array{"10"}}, {"blank", false}});
        win.setFilter(grid->filterArea, conditions);
        REQUIRE(!grid->isRowHidden(2) && grid->isRowHidden(3));
        REQUIRE(grid->filteredColumns.size() == 2);
        win.history(false);
        REQUIRE(!grid->isRowHidden(3) && grid->filteredColumns.size() == 1);
        win.history(true);
        REQUIRE(grid->isRowHidden(3) && grid->filteredColumns.size() == 2);
        auto filteredPath = tmp.filePath("Отбор.xlsx");
        REQUIRE(win.saveFile(filteredPath));
        REQUIRE(win.openFile(filteredPath));
        REQUIRE(win.filterInfo()["range"] == "B2:D7");
        REQUIRE(grid->filteredColumns.size() == 2);
        REQUIRE(grid->isRowHidden(3) && grid->isRowHidden(4));
        qInfo() << "AutoFilter round trip OK";
        selectRange("B2:C7");
        win.copyVisible();
        REQUIRE(QApplication::clipboard()->text() == "Город\tКоличество\nРостов\t10");
        auto copied = QJsonDocument::fromJson(QApplication::clipboard()->mimeData()->data(win.clipType)).object();
        REQUIRE(copied["content"].toObject()["values"].toArray().size() == 2);
        selectRange("C3:C7");
        win.clearRange();
        REQUIRE(model->cell(2, 2)["value"].isNull());
        REQUIRE(model->cell(3, 2)["value"].toDouble() == 20);
        win.history(false);
        REQUIRE(model->cell(2, 2)["value"].toDouble() == 10);
        REQUIRE(win.write(3, 2, Array{Array{10}}));
        win.reapplyFilter(false);
        REQUIRE(!grid->isRowHidden(3) && grid->isRowHidden(4));
        win.resetFilters->click();
        REQUIRE(grid->filteredColumns.isEmpty() && win.toggleFilters->isChecked());
        REQUIRE(!grid->isRowHidden(4) && !grid->isRowHidden(5));
        win.setFilter(grid->filterArea, Array{Obj{{"column", 2}, {"values", Array{}}, {"blank", true}}});
        REQUIRE(grid->isRowHidden(2) && !grid->isRowHidden(5) && grid->isRowHidden(6));
        win.toggleFilters->click();
        REQUIRE(win.filterInfo().isEmpty() && !grid->filterArea.isValid());
        REQUIRE(!grid->isRowHidden(2) && !grid->isRowHidden(6));
        selectRange("B2:C6");
        win.toggleFilter();
        REQUIRE(win.filterInfo()["range"] == "B2:C6");
        qInfo() << "AutoFilter OK";
        GreenSortTest::run(win, tmp);
        qInfo() << "Green OK";
    }
};
int main(int argc, char **argv) {
    QTemporaryDir settings;
    REQUIRE(settings.isValid());
    qputenv("XDG_CONFIG_HOME", settings.path().toUtf8());
    QApplication app(argc, argv);
    configureApp(app, "Green");
    QTimer watchdog;
    QObject::connect(&watchdog, &QTimer::timeout, [] {
        if (auto box = qobject_cast<QMessageBox *>(QApplication::activeModalWidget()))
            qFatal("Unexpected dialog: %s", qPrintable(box->text()));
    });
    watchdog.start(100);
    Green window;
    try {
        GreenTest::run(window, app.arguments().at(1));
    } catch (QString error) {
        qFatal("%s", qPrintable(error));
    }
}
