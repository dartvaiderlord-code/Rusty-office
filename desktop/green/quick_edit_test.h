#pragma once

class GreenQuickEditTest {
    static void fillHandle(Green &win, const QTemporaryDir &tmp) {
        REQUIRE(win.openFile({}));
        auto grid = win.grid;
        auto viewport = grid->viewport();
        auto cell = [&](const QString &ref) {
            const auto p = position(ref);
            return win.cells->index(p.y(), p.x());
        };
        auto value = [&](const QString &ref) { return cell(ref).data(Qt::EditRole).toString(); };
        auto select = [&](const QString &from) {
            win.location->setText(from);
            win.goTo();
        };
        auto drag = [&](const QString &from, const QString &to, const QString &expected,
                        Qt::KeyboardModifiers keys = Qt::NoModifier, bool cancel = false,
                        const QString &snapshot = {}) {
            select(from);
            const auto source = win.selection();
            const auto handle = grid->visualRect(source.bottomRight()).bottomRight() - QPoint(1, 1);
            const auto target = grid->visualRect(cell(to));
            const auto end = target.center();
            REQUIRE(viewport->rect().contains(handle) && viewport->rect().contains(end));
            const auto old = value(to);
            QTest::mousePress(viewport, Qt::LeftButton, keys, handle);
            QMouseEvent move(QEvent::MouseMove, end, viewport->mapToGlobal(end), Qt::NoButton,
                             Qt::LeftButton, keys);
            QApplication::sendEvent(viewport, &move);
            REQUIRE(value(to) == old);

            // The live outline must reach the far edge before mouse release.
            const auto p = position(to);
            QRect edge;
            if (p.y() < source.top() || p.y() > source.bottom())
                edge = {target.left() + 3, (p.y() < source.top() ? target.top() : target.bottom()) - 2,
                        target.width() - 6, 5};
            else
                edge = {(p.x() < source.left() ? target.left() : target.right()) - 2, target.top() + 3,
                        5, target.height() - 6};
            const auto image = viewport->grab(edge.intersected(viewport->rect())).toImage();
            int ink = 0;
            for (int y = 0; y < image.height(); ++y)
                for (int x = 0; x < image.width(); ++x)
                    ink += image.pixelColor(x, y).rgb() == qRgb(16, 115, 84);
            REQUIRE(ink > 0);
            if (!snapshot.isEmpty())
                REQUIRE(win.grab().save(snapshot));
            if (cancel)
                QTest::keyClick(grid, Qt::Key_Escape);
            QTest::mouseRelease(viewport, Qt::LeftButton, keys, end);
            REQUIRE(reference(win.selection()) == expected);
            if (cancel)
                REQUIRE(value(to) == old);
        };
        // Check each row's own trend on a rectangular selection.
        REQUIRE(win.write(1, 0, Array{Array{"Изделие", "Январь", "Февраль", "Март", "Апрель", "Май"}}));
        REQUIRE(win.write(2, 0, Array{Array{"Панели"}, Array{"Рамы"}, Array{"Стойки"}}));
        REQUIRE(win.write(2, 4, Array{Array{140, 150}, Array{70, 65}, Array{32, 32}}));
        select("A2:F2");
        win.formatCells({{"bold", true}, {"fill", "145A47"}, {"color", "FFFFFF"}}, false);
        select("A3:A5");
        win.formatCells({{"bold", true}, {"fill", "D9E7F5"}, {"color", "14395F"}}, false);
        const auto plan = tmp.filePath("План выпуска.xlsx");
        REQUIRE(win.saveFile(plan));
        win.setZoom(150);
        QTest::qWait(50);
        drag("E3:F5", "B5", "B3:F5", Qt::NoModifier, false, "green-fill-left.png");
        REQUIRE(value("B3") == "110" && value("B4") == "85" && value("B5") == "32");
        win.setZoom(100);
        win.history(false);
        REQUIRE(value("B3").isEmpty() && value("D5").isEmpty() && value("F5") == "32");
        win.history(true);
        REQUIRE(win.saveFile(plan) && win.openFile(plan));
        REQUIRE(value("B3") == "110" && value("B4") == "85" && value("B5") == "32");

        REQUIRE(win.openFile({}));
        REQUIRE(win.write(5, 5, Array{Array{Obj{{"formula", "=$A6+F$1+$A$1"}}}}));
        REQUIRE(win.write(5, 2, Array{Array{"original"}}));
        QApplication::clipboard()->setText("keep");
        drag("F6", "F2", "F6:F6", Qt::NoModifier, true);
        drag("F6", "F2", "F2:F6");
        REQUIRE(value("F2") == "=$A2+F$1+$A$1" && value("F5") == "=$A5+F$1+$A$1");
        win.history(false);
        REQUIRE(value("F2").isEmpty() && value("F5").isEmpty());
        drag("F6", "B6", "B6:F6");
        REQUIRE(value("B6") == "=$A6+B$1+$A$1" && value("C6") == "=$A6+C$1+$A$1");
        win.history(false);
        REQUIRE(value("C6") == "original" && value("F6") == "=$A6+F$1+$A$1");
        select("B6:F6");
        win.fillSelection(false, true);
        REQUIRE(value("B6") == "=$A6+B$1+$A$1");
        win.history(false);
        select("F2:F6");
        win.fillSelection(true, true);
        REQUIRE(value("F2") == "=$A2+F$1+$A$1");
        win.history(false);

        REQUIRE(win.write(4, 3, Array{Array{13, 16}, Array{16, 19}}));
        drag("D5:E5", "A5", "A5:E5", Qt::ControlModifier);
        REQUIRE(value("A5") == "16" && value("B5") == "13" && value("C5") == "16");
        win.history(false);
        drag("D5:E5", "A5", "A5:E5");
        REQUIRE(value("A5") == "4" && value("B5") == "7" && value("C5") == "10");
        drag("D5:D6", "D2", "D2:D6");
        REQUIRE(value("D2") == "4" && value("D4") == "10");
        drag("D5:D6", "D8", "D5:D8");
        drag("D5:E5", "G5", "D5:G5");
        REQUIRE(value("D8") == "22" && value("G5") == "22");
        REQUIRE(win.write(9, 4, Array{Array{40729}}));
        select("E10");
        win.style("number_format", 14);
        drag("E10", "E7", "E7:E10");
        REQUIRE(cell("E7").data().toString() == "02.07.2011");
        REQUIRE(QApplication::clipboard()->text() == "keep");
        REQUIRE(win.write(39, 25, Array{Array{77}}));
        const auto file = tmp.filePath("Заполнение.xlsx");
        REQUIRE(win.saveFile(file) && win.openFile(file));
        REQUIRE(value("A5") == "4" && value("D2") == "4" && value("F6") == "=$A6+F$1+$A$1");
        REQUIRE(cell("E7").data().toString() == "02.07.2011");
        // Moving past the viewport should scroll back, with no writes on Escape.
        for (bool up : {true, false}) {
            select("Z40");
            grid->scrollTo(cell("Z40"), QAbstractItemView::PositionAtCenter);
            auto bar = up ? grid->verticalScrollBar() : grid->horizontalScrollBar();
            const auto before = bar->value();
            const auto box = grid->visualRect(cell("Z40"));
            const auto handle = box.bottomRight() - QPoint(1, 1);
            REQUIRE(before > 0 && viewport->rect().contains(handle));
            const auto end = up ? QPoint(box.center().x(), -10) : QPoint(-10, box.center().y());
            QTest::mousePress(viewport, Qt::LeftButton, Qt::NoModifier, handle);
            QMouseEvent move(QEvent::MouseMove, end, viewport->mapToGlobal(end), Qt::NoButton,
                             Qt::LeftButton, Qt::NoModifier);
            QApplication::sendEvent(viewport, &move);
            REQUIRE(QTest::qWaitFor([&] { return bar->value() < before; }, 1500));
            QTest::keyClick(grid, Qt::Key_Escape);
            QTest::mouseRelease(viewport, Qt::LeftButton, Qt::NoModifier, end);
            REQUIRE(!win.modified && value("Z40") == "77" && reference(win.selection()) == "Z40:Z40");
        }
        qInfo() << "Four-way fill handle preview, formulas, series, dates, Ctrl+copy, autoscroll, Escape, undo and reopen OK";
    }

public:
    static void run(Green &win, const QTemporaryDir &tmp) {
        fillHandle(win, tmp);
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
