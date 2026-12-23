#pragma once

class GreenQuickEditTest {
public:
    static void run(Green &win, const QTemporaryDir &tmp) {
        auto grid = win.grid;
        auto model = win.cells;
        auto select = [&](const QString &ref) {
            win.location->setText(ref);
            win.goTo();
        };
        REQUIRE(win.openFile({}));
        QTest::qWait(50);
        REQUIRE(win.write(0, 0, Array{Array{1, 2, 3}, Array{4, "before", 5}}));
        QApplication::clipboard()->setText("keep");
        select("B2:C3");
        QTest::keyClick(grid, Qt::Key_Equal);
        REQUIRE(win.formulaPending);
        QTest::keyClicks(win.formula, "$A1+B$1");
        QTest::keyClick(win.formula, Qt::Key_Return, Qt::ControlModifier);
        REQUIRE(!win.formulaPending && reference(win.selection()) == "B2:C3");
        REQUIRE(model->cell(1, 1)["formula"].toString() == "=$A1+B$1");
        REQUIRE(model->cell(2, 2)["formula"].toString() == "=$A2+C$1");
        REQUIRE(model->cell(2, 2)["value"].toDouble() == 7);
        REQUIRE(QApplication::clipboard()->text() == "keep");
        win.history(false);
        REQUIRE(model->cell(1, 1)["value"].toString() == "before");
        REQUIRE(model->cell(1, 2)["value"].toDouble() == 5);
        REQUIRE(model->cell(2, 2)["formula"].toString().isEmpty());
        win.history(true);
        REQUIRE(model->cell(2, 2)["value"].toDouble() == 7);

        select("D2:E3");
        QTest::keyClicks(grid, "4");
        auto input = qobject_cast<QLineEdit *>(grid->indexWidget(grid->currentIndex()));
        REQUIRE(input && grid->editing());
        QTest::keyClicks(input, "2");
        QTest::keyClick(input, Qt::Key_Return, Qt::ControlModifier);
        REQUIRE(!grid->editing() && reference(win.selection()) == "D2:E3");
        REQUIRE(model->cell(1, 3)["value"].toDouble() == 42);
        REQUIRE(model->cell(2, 4)["value"].toDouble() == 42);
        win.history(false);
        REQUIRE(model->cell(1, 3)["value"].toDouble() == 0);
        REQUIRE(model->cell(2, 4)["value"].toDouble() == 0);
        select("D2:E3");
        win.formula->setFocus();
        QTest::keyClicks(win.formula, "'001");
        QTest::keyClick(win.formula, Qt::Key_Enter, Qt::ControlModifier);
        REQUIRE(model->cell(2, 4)["value"].toString() == "001");

        select("A1:C1");
        win.summarize();
        REQUIRE(win.selectionStats.size() == 6);
        REQUIRE(win.selectionStats.at(3).second == "6");
        REQUIRE(win.selectionStats.at(4).second == "1");
        REQUIRE(win.selectionStats.at(5).second == "3");
        auto menu = win.statisticsMenu();
        REQUIRE(menu && menu->actions().size() == 7);
        menu->actions().at(4)->trigger();
        menu->deleteLater();
        REQUIRE(QApplication::clipboard()->text() == "6");
        qInfo() << "Ctrl+Enter, formula fill and copy selection statistics OK";
        select("D2:E3");
        QTest::keyClick(grid, Qt::Key_Space, Qt::ControlModifier);
        REQUIRE(reference(win.selection()) == "D1:E1048576");
        select("D2:E3");
        QTest::keyClick(grid, Qt::Key_Space, Qt::ShiftModifier);
        REQUIRE(reference(win.selection()) == "A2:XFD3");
        select("F1");
        QTest::keyClick(grid, Qt::Key_Semicolon, Qt::ControlModifier);
        REQUIRE(win.formulaPending && QDate::fromString(win.formula->text(), "dd.MM.yyyy").isValid());
        QTest::keyClick(win.formula, Qt::Key_Escape);
        REQUIRE(!win.formulaPending && model->cell(0, 5)["value"].toString().isEmpty());
        QTest::keyClick(grid, Qt::Key_Semicolon, Qt::ControlModifier | Qt::ShiftModifier);
        REQUIRE(win.formulaPending && QTime::fromString(win.formula->text(), "HH:mm:ss").isValid());
        QTest::keyClick(win.formula, Qt::Key_Escape);

        select("F1:F2");
        win.style("number_format", 14);
        QTest::keyClick(grid, Qt::Key_Semicolon, Qt::ControlModifier);
        const auto date = win.formula->text();
        QTest::keyClick(win.formula, Qt::Key_Return, Qt::ControlModifier);
        REQUIRE(model->cell(1, 5)["value"].isDouble());
        REQUIRE(model->index(1, 5).data().toString() == date);
        qInfo() << "Date/time drafts, date fill and row/column selection OK";
        grid->hideRow(2);
        bool refused = false;
        try {
            win.requireFillArea(QRect(3, 1, 2, 2));
        } catch (const QString &error) {
            refused = error.contains("скрыта");
        }
        REQUIRE(refused);
        grid->showRow(2);
        const auto initial = grid->columnWidth(0);
        REQUIRE(win.write(8000, 0, Array{Array{"Длинное название из строки далеко за пределами экрана"}}));
        select("A1:B2");
        auto header = grid->horizontalHeader();
        QTest::mouseDClick(header->viewport(), Qt::LeftButton, Qt::NoModifier,
                            QPoint(header->sectionViewportPosition(1) - 1, header->height() / 2));
        REQUIRE(grid->columnWidth(0) > initial && grid->columnWidth(1) == initial);
        win.history(false);
        REQUIRE(grid->columnWidth(0) == initial);
        win.autoFit();
        const int wide = grid->columnWidth(0), narrow = grid->columnWidth(1);
        REQUIRE(wide > initial && narrow < initial && grid->columnWidth(2) == initial);
        win.history(false);
        REQUIRE(grid->columnWidth(0) == initial && grid->columnWidth(1) == initial);
        win.history(true);
        const auto path = tmp.filePath("Ширина.xlsx");
        REQUIRE(win.saveFile(path));
        REQUIRE(win.openFile(path));
        REQUIRE(grid->columnWidth(0) == wide && grid->columnWidth(1) == narrow);
        qInfo() << "Column auto-fit, double-click, undo and round trip OK";
        auto drag = [](QHeaderView *header, int delta) {
            auto viewport = header->viewport();
            const bool rows = header->orientation() == Qt::Vertical;
            const int edge = header->sectionViewportPosition(1) - 1;
            const auto start = rows ? QPoint(header->width() / 2, edge) : QPoint(edge, header->height() / 2);
            QTest::mousePress(viewport, Qt::LeftButton, Qt::NoModifier, start);
            QPoint point;
            for (int step : {delta / 2, delta}) {
                point = start + (rows ? QPoint(0, step) : QPoint(step, 0));
                QMouseEvent event(QEvent::MouseMove, point, viewport->mapToGlobal(point), Qt::NoButton,
                                  Qt::LeftButton, Qt::NoModifier);
                QApplication::sendEvent(viewport, &event);
            }
            QTest::mouseRelease(viewport, Qt::LeftButton, Qt::NoModifier, point);
        };
        win.setZoom(125);
        const int oldWidth = grid->columnWidth(0), oldHeight = grid->rowHeight(0);
        grid->setColumnWidth(0, oldWidth + 18);
        grid->setColumnWidth(0, oldWidth);
        REQUIRE(!win.modified);
        drag(grid->horizontalHeader(), 40);
        REQUIRE(win.modified && grid->columnWidth(0) == oldWidth + 40);
        drag(grid->verticalHeader(), 20);
        REQUIRE(grid->rowHeight(0) == oldHeight + 20);
        win.history(false);
        REQUIRE(grid->columnWidth(0) == oldWidth + 40 && grid->rowHeight(0) == oldHeight);
        win.history(false);
        REQUIRE(grid->columnWidth(0) == oldWidth);
        win.history(true);
        win.history(true);
        REQUIRE(win.saveFile(path));
        REQUIRE(win.openFile(path));
        REQUIRE(!win.modified && grid->columnWidth(0) == oldWidth + 40);
        REQUIRE(grid->rowHeight(0) == oldHeight + 20);
        win.setZoom(100);
        REQUIRE(!win.modified && qAbs(grid->columnWidth(0) - wide - 32) <= 1);
        REQUIRE(qAbs(grid->rowHeight(0) - 43) <= 1);
        REQUIRE(win.openFile({}));
        QTest::mouseClick(header->viewport(), Qt::LeftButton, Qt::NoModifier, QPoint(15, 12));
        REQUIRE(reference(win.selection()) == "A1:A1048576" && !win.modified);
        select("A1");
        const auto emptyHeight = grid->rowHeight(0);
        drag(grid->verticalHeader(), 15);
        REQUIRE(win.modified && grid->rowHeight(0) == emptyHeight + 15);
        win.history(false);
        REQUIRE(grid->rowHeight(0) == emptyHeight);
        REQUIRE(win.saveFile(tmp.filePath("Пустая строка.xlsx")));
        REQUIRE(win.openFile({}));
        qInfo() << "Manual header resizing at zoom, empty row, single undo, save and reopen OK";
    }
};
