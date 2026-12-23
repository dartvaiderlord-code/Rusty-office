#pragma once

class GreenBordersTest {
    static void checkDefinitions() {
        using namespace Borders;
        QXmlStreamReader reader(QStringLiteral(
            "<border diagonalUp='true' diagonalDown='1'><start style='thin'><color indexed='10'/></start>"
            "<right style='mediumDashed'/><top style='none'/><bottom style='double'><color rgb='FF006699'/>"
            "</bottom><diagonal style='dashDot'><color rgb='FFAABBCC'/></diagonal></border>"));
        REQUIRE(reader.readNextStartElement());
        const auto borders = Borders::read(reader, WorkbookColors{});
        REQUIRE(borders[Left].pattern == Thin && borders[Left].ink == qRgb(255, 0, 0));
        REQUIRE(borders[Right].pattern == MediumDashed && borders[Right].ink == qRgb(0, 0, 0));
        REQUIRE(!borders[Top] && borders[Bottom].pattern == Double);
        REQUIRE(borders[Bottom].ink == qRgb(0, 102, 153));
        REQUIRE(borders[Up] == borders[Down] && borders[Up].pattern == DashDot);
        REQUIRE(borders[Up].ink == qRgb(170, 187, 204));
        for (int i = 0; i < PatternCount; ++i) {
            QImage image(100, 19, QImage::Format_RGB32);
            image.fill(Qt::white);
            QPainter painter(&image);
            Borders::draw(painter, QLineF(1, 9, 97, 9), {Pattern(i)}, 1.);
            painter.end();
            int ink = 0;
            for (int y = 0; y < image.height(); ++y)
                for (int x = 0; x < image.width(); ++x)
                    ink += image.pixelColor(x, y) != Qt::white;
            REQUIRE((i == None) == (ink == 0));
            if (i == Thick)
                REQUIRE(ink > 250);
            if (i == Double) {
                REQUIRE(image.pixelColor(30, 8) == Qt::black);
                REQUIRE(image.pixelColor(30, 9) == Qt::white);
                REQUIRE(image.pixelColor(30, 10) == Qt::black);
            }
        }
    }

    static void configureDialog() {
        using namespace Borders;
        auto dialog = QApplication::activeModalWidget();
        REQUIRE(dialog && dialog->objectName() == "bordersDialog");
        auto chip = [&](QString color) {
            auto button = dialog->findChild<QToolButton *>("borderInk" + color);
            REQUIRE(button);
            button->click();
        };
        auto styles = dialog->findChild<QListWidget *>("borderStyles");
        auto preview = dialog->findChild<QWidget *>("borderPreview");
        auto apply = dialog->findChild<QPushButton *>("applyBorders");
        REQUIRE(styles && styles->count() == PatternCount && preview && apply);
        REQUIRE(!apply->isEnabled());
        auto option = [&](Preset preset) {
            auto button = dialog->findChild<QToolButton *>("borderPreset" + QString::number(preset));
            REQUIRE(button && button->isEnabled());
            button->click();
        };
        styles->setCurrentRow(Medium);
        chip("17679F");
        option(Outline);
        REQUIRE(apply->isEnabled());
        styles->setCurrentRow(Dashed);
        chip("107354");
        option(Interior);
        const auto box = preview->rect().adjusted(17, 15, -17, -15);
        const auto midpoint = QPoint(box.center().x(), box.bottom());
        styles->setCurrentRow(Double);
        chip("BD3546");
        QTest::mouseClick(preview, Qt::LeftButton, Qt::NoModifier, midpoint);
        auto bottom = dialog->findChild<QToolButton *>("border_bottom");
        REQUIRE(bottom && bottom->isChecked());
        QTest::mouseClick(preview, Qt::LeftButton, Qt::NoModifier, midpoint);
        REQUIRE(!bottom->isChecked());
        QTest::mouseClick(preview, Qt::LeftButton, Qt::NoModifier, midpoint);
        REQUIRE(bottom->isChecked());
        auto right = dialog->findChild<QToolButton *>("border_right");
        REQUIRE(right && right->isChecked());
        REQUIRE(dialog->grab().save("green-borders.png"));
        apply->click();
    }

public:
    static void run(Green &win, const QTemporaryDir &tmp) {
        using namespace Borders;
        checkDefinitions();
        REQUIRE(win.openFile({}));
        auto grid = win.grid;
        auto model = win.cells;
        const auto &sheet = model->sheet;
        auto select = [&](const QString &address) {
            win.location->setText(address);
            win.goTo();
        };
        auto value = [&](int row, int col) { return model->cell(row, col).value("value"); };
        auto focus = [&] {
            QApplication::setActiveWindow(&win);
            grid->setFocus();
            QTest::qWait(50);
        };
        focus();
        REQUIRE(win.write(1, 1, Array{
            Array{"Регион", "План", "Продажи", "Выполнение"},
            Array{"Север", 450, 480, Obj{{"formula", "=D3/C3"}}},
            Array{"Центр", 310, 285, Obj{{"formula", "=D4/C4"}}},
            Array{"Восток", 720, 744, Obj{{"formula", "=D5/C5"}}},
            Array{"Запад", 500, 530, Obj{{"formula", "=D6/C6"}}},
            Array{"Итого", Obj{{"formula", "=SUM(C3:C6)"}}, Obj{{"formula", "=SUM(D3:D6)"}},
                  Obj{{"formula", "=D7/C7"}}}}));
        select("B2:E7");
        win.layoutCommand({{"action", "table_style"}, {"range", "B2:E7"}, {"header", true},
                           {"bands", true}, {"accent", "17679F"}, {"stripe", "ECF5FB"}});
        select("E3:E7");
        win.style("number_format", 10);
        select("B7:E7");
        win.style("bold", true);
        select("B2:E7");
        QTimer::singleShot(45, &win, [] { configureDialog(); });
        QTest::keyClick(grid, Qt::Key_1, Qt::ControlModifier);
        REQUIRE(sheet.border(1, 1)[Top].pattern == Medium);
        REQUIRE(sheet.border(1, 1)[Left].ink == qRgb(23, 103, 159));
        REQUIRE(sheet.border(2, 1)[Right].pattern == Dashed);
        REQUIRE(sheet.border(3, 2)[Top].ink == qRgb(16, 115, 84));
        REQUIRE(sheet.border(6, 3)[Bottom].pattern == Double);
        REQUIRE(sheet.border(6, 4)[Bottom].ink == qRgb(189, 53, 70));
        REQUIRE(sheet.format(6, 4)["number_format"].toInt() == 10);
        REQUIRE(value(6, 3).toInt() == 2039);
        REQUIRE(model->cell(6, 4)["formula"].toString() == "=D7/C7");
        win.history(false);
        REQUIRE(!sheet.border(1, 1)[Left] && !sheet.border(6, 4)[Bottom]);
        win.history(true);
        REQUIRE(sheet.border(1, 1)[Left].pattern == Medium);
        select("B3:E6");
        win.style("italic", true);
        REQUIRE(sheet.border(2, 1)[Left].ink == qRgb(23, 103, 159));
        REQUIRE(sheet.format(2, 4)["number_format"].toInt() == 10);
        select("G3");
        focus();
        const int borderX = grid->columnViewportPosition(1) - 1;
        const int borderY = grid->rowViewportPosition(3) + grid->rowHeight(3) / 2;
        const auto image = grid->viewport()->grab().toImage();
        REQUIRE(image.pixelColor(borderX, borderY).rgb() == qRgb(23, 103, 159));
        REQUIRE(win.grab().save("green-borders-sheet.png"));
        select("B2:E7");
        win.pictures->copyCells();
        auto snapshot = QApplication::clipboard()->image();
        REQUIRE(snapshot.pixelColor(0, 40).rgb() == qRgb(23, 103, 159));

        select("G3");
        Patch cross;
        cross.set(Up, {DashDot, qRgb(112, 62, 153)});
        cross.set(Down, {DashDot, qRgb(112, 62, 153)});
        win.applyBorders(win.borderRanges(), cross);
        REQUIRE(sheet.border(2, 6)[Up] == sheet.border(2, 6)[Down]);
        REQUIRE(sheet.border(2, 6)[Down].pattern == DashDot);
        REQUIRE(summarize(sheet, {QRect(6, 2, 2, 1)}).mixed[Up]);
        auto menu = win.findChild<QMenu *>("cellBorders");
        REQUIRE(menu);
        for (auto action : menu->actions())
            if (action->data().toInt() == BoldOutline)
                action->trigger();
        REQUIRE(sheet.border(2, 6)[Left].pattern == Thick && sheet.border(2, 6)[Down]);
        QTest::keyClick(grid, Qt::Key_Minus, Qt::ControlModifier | Qt::ShiftModifier);
        REQUIRE(!sheet.border(2, 6)[Left] && !sheet.border(2, 6)[Down]);
        QTest::keyClick(grid, Qt::Key_7, Qt::ControlModifier | Qt::ShiftModifier);
        REQUIRE(sheet.border(2, 6)[Right] && !sheet.border(2, 6)[Down]);
        win.history(false);
        win.history(false);
        REQUIRE(sheet.border(2, 6)[Up].pattern == DashDot);

        const auto preset = sheet.stylePreset(2, 6);
        REQUIRE(preset["edges"].toObject().size() == 6);
        select("G4");
        win.formatCells(preset, false);
        REQUIRE(sheet.border(3, 6) == sheet.border(2, 6));
        win.history(false);
        REQUIRE(!sheet.border(3, 6)[Down]);

        select("B2:C2");
        QApplication::clipboard()->setText("do not replace");
        QTest::keyClick(grid, Qt::Key_C, Qt::ControlModifier | Qt::ShiftModifier);
        REQUIRE(grid->formatPainting() && win.brush->isChecked());
        auto target = model->index(2, 6);
        QTest::mouseClick(grid->viewport(), Qt::LeftButton, Qt::NoModifier, grid->visualRect(target).center());
        REQUIRE(!grid->formatPainting() && reference(win.selection()) == "G3:H3");
        REQUIRE(sheet.styleId(2, 6) == sheet.styleId(1, 1));
        REQUIRE(sheet.styleId(2, 7) == sheet.styleId(1, 2));
        REQUIRE(value(2, 6).isNull());
        REQUIRE(QApplication::clipboard()->text() == "do not replace");
        win.history(false);
        REQUIRE(sheet.border(2, 6)[Down].pattern == DashDot);
        select("E3");
        QTest::mouseDClick(win.brush, Qt::LeftButton);
        REQUIRE(grid->formatPainting() && win.repeatBrush);
        select("E4:E5");
        QTest::keyClick(grid, Qt::Key_Return);
        REQUIRE(grid->formatPainting());
        REQUIRE(sheet.styleId(3, 4) == sheet.styleId(2, 4));
        REQUIRE(model->cell(3, 4)["formula"].toString() == "=D4/C4");
        QTest::keyClick(grid, Qt::Key_Escape);
        REQUIRE(!grid->formatPainting());
        win.history(false);
        const auto file = tmp.filePath("Границы.xlsx");
        REQUIRE(win.saveFile(file));
        REQUIRE(win.openFile(file));
        REQUIRE(sheet.border(2, 6)[Up].pattern == DashDot);
        REQUIRE(sheet.border(2, 6)[Down].ink == qRgb(112, 62, 153));
        REQUIRE(sheet.border(6, 4)[Bottom].pattern == Double);
        REQUIRE(sheet.format(6, 4)["number_format"].toInt() == 10);
        REQUIRE(value(6, 3).toInt() == 2039);

        select("B9:C10");
        auto second = QItemSelection(model->index(8, 4), model->index(9, 5));
        grid->selectionModel()->select(second, QItemSelectionModel::Select);
        REQUIRE(win.borderRanges().size() == 2);
        win.quickBorders(Outline);
        REQUIRE(sheet.border(8, 1)[Left] && sheet.border(9, 5)[Right]);
        REQUIRE(!sheet.border(8, 3)[Top]);
        win.history(false);
        REQUIRE(!sheet.border(8, 1)[Left] && !sheet.border(9, 5)[Right]);

        win.layoutCommand({{"action", "merge"}, {"range", "B9:C10"}});
        select("B9");
        REQUIRE(win.borderRanges().first() == QRect(1, 8, 2, 2));
        win.quickBorders(GridLines);
        REQUIRE(sheet.border(8, 1)[Left] && sheet.border(9, 2)[Right]);
        REQUIRE(!sheet.border(8, 1)[Right] && !sheet.border(8, 1)[Bottom]);
        win.history(false);
        win.history(false);
        REQUIRE(win.saveFile(tmp.filePath("Диапазоны.xlsx")));
        REQUIRE(win.openFile({}));
        focus();
        qInfo() << "Cell borders, diagonal directions, rendering, brush, independent styles and undo OK";
    }
};
