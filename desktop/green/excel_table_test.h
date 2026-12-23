#pragma once

class GreenExcelTableTest {
    static void chooseStyle() {
        auto dialog = QApplication::activeModalWidget();
        REQUIRE(dialog && dialog->objectName() == "excelTableDialog");
        auto families = dialog->findChild<QTabBar *>("tableStyleFamilies");
        auto apply = dialog->findChild<QPushButton *>("applyTableOptions");
        auto style = dialog->findChild<QToolButton *>("excelStyle4");
        auto columns = dialog->findChild<QCheckBox *>("column_stripes");
        REQUIRE(families && families->currentIndex() == 1 && apply && !apply->isEnabled());
        REQUIRE(columns && !columns->isChecked() && style);
        families->setCurrentIndex(2);
        REQUIRE(style->property("styleId") == "TableStyleDark4");
        families->setCurrentIndex(0);
        REQUIRE(style->property("styleId") == "TableStyleLight4");
        families->setCurrentIndex(1);
        REQUIRE(style->property("styleId") == "TableStyleMedium4");
        style->click();
        columns->click();
        REQUIRE(apply->isEnabled() && style->isChecked());
        REQUIRE(dialog->grab().save("green-excel-table.png"));
        apply->click();
    }

public:
    static void run(Green &win, const QTemporaryDir &tmp, const QString &examples) {
        const QString extra = qEnvironmentVariable("RUSTY_TEST_TABLES");
        if (!extra.isEmpty()) {
            for (const auto &name : {"tableStyle.xlsx", "DataTableCities.xlsx", "TablesWithDifferentHeaders.xlsx",
                                      "50867_with_table.xlsx", "ExcelTables.xlsx"}) {
                REQUIRE(win.openFile(QDir(extra).filePath(name)));
                int count = 0;
                for (int i = 0; i < win.sheets->count(); ++i) {
                    win.switchSheet(i);
                    const auto &sheet = win.cells->sheet;
                    for (const auto &table : sheet.tables.objects) {
                        ++count;
                        const int r = table.area.top(), c = table.area.left();
                        REQUIRE(!sheet.displayedFormat(r, c).isEmpty());
                        if (table.title() == "TestTableStyle") {
                            REQUIRE(sheet.displayedFormat(r, c)["color"] == "FF0000");
                            REQUIRE(sheet.displayedBorder(table.area.bottom(), c)[Borders::Top].pattern ==
                                    Borders::Double);
                        }
                    }
                }
                REQUIRE(count > 0);
            }
            qInfo("Five external Apache POI table workbooks OK");
        }
        // The source checkout can be read-only. Work on private copies
        // so the normal sibling recovery store never writes into fixtures.
        const auto source = QDir(examples).absoluteFilePath("../tests/fixtures/");
        for (const auto &name : {"native-table.xlsx", "table-styles.xlsx"})
            REQUIRE(QFile::copy(source + name, tmp.filePath(name)));
        REQUIRE(win.openFile(tmp.filePath("native-table.xlsx")));
        auto model = win.cells;
        const auto &sheet = model->sheet;
        const auto &tables = sheet.tables.objects;
        auto grid = win.grid;
        auto background = [&](int row, int col) {
            return model->index(row, col).data(Qt::BackgroundRole).value<QColor>();
        };
        auto select = [&](const QString &address) {
            win.location->setText(address);
            win.goTo();
        };
        QApplication::setActiveWindow(&win);
        select("H4");
        QTest::qWait(100);
        REQUIRE(win.grab().save("green-excel-sheet.png"));
        REQUIRE(tables.size() == 1 && tables.first().name() == "Orders");
        REQUIRE(tables.first().title() == "TableStyleMedium9");
        REQUIRE(background(1, 1) == QColor("#4F81BD"));
        REQUIRE(sheet.displayedFormat(1, 3)["color"] == "FFFFFF");
        REQUIRE(sheet.displayedBorder(1, 3)[Borders::Bottom].pattern == Borders::Thick);
        REQUIRE(sheet.displayedFormat(2, 1)["bold"].toBool());
        REQUIRE(background(2, 2) == QColor("#FFE599"));
        REQUIRE(sheet.displayedFormat(2, 2)["color"] == "713600");
        REQUIRE(background(3, 3) == QColor("#C6EFCE"));
        REQUIRE(background(2, 3) == background(4, 3) && background(2, 3) != background(5, 3));
        REQUIRE(!sheet.format(2, 3).contains("fill"));
        REQUIRE(model->index(2, 5).data().toString().contains("21"));
        REQUIRE(grid->filterArea == QRect(1, 1, 5, 7));
        REQUIRE(win.chooseValues->isEnabled() && !win.toggleFilters->isEnabled());
        REQUIRE(grid->isRowHidden(7));
        select("D2");
        win.style("color", "000000");
        REQUIRE(sheet.displayedFormat(1, 3)["color"] == "000000");
        win.history(false);
        REQUIRE(sheet.displayedFormat(1, 3)["color"] == "FFFFFF");
        select("B3");
        QTimer::singleShot(45, &win, chooseStyle);
        QTest::keyClick(grid, Qt::Key_T, Qt::ControlModifier);
        REQUIRE(tables.first().title() == "TableStyleMedium4" && tables.first().info["column_stripes"].toBool());
        REQUIRE(background(2, 2) == QColor("#FFE599"));
        win.history(false);
        REQUIRE(tables.first().title() == "TableStyleMedium9" && !tables.first().info["column_stripes"].toBool());
        win.history(true);
        win.setFilter(grid->filterArea, Array{Obj{{"column", 2}, {"values", Array{"Север"}}}});
        REQUIRE(!grid->isRowHidden(2) && grid->isRowHidden(3) && !grid->isRowHidden(4));
        REQUIRE(grid->isRowHidden(5) && grid->isRowHidden(6) && grid->isRowHidden(7));
        REQUIRE(background(2, 4) != background(4, 4));
        auto path = tmp.filePath("Заказы по регионам.xlsx");
        REQUIRE(win.saveFile(path));
        REQUIRE(win.openFile(path));
        REQUIRE(tables.first().title() == "TableStyleMedium4" && grid->filteredColumns.contains(1));
        REQUIRE(grid->isRowHidden(3) && grid->isRowHidden(7));
        win.reapplyFilter(true);
        REQUIRE(!grid->isRowHidden(3) && !grid->isRowHidden(5) && grid->isRowHidden(7));
        REQUIRE(win.saveFile(path));

        REQUIRE(win.openFile(tmp.filePath("table-styles.xlsx")));
        REQUIRE(tables.size() == 2 && tables.first().title() == "Изумруд" && tables.first().totals());
        REQUIRE(!tables.last().header() && !grid->filterArea.isValid());
        REQUIRE(!win.chooseValues->isEnabled() && !win.toggleFilters->isEnabled());
        REQUIRE(background(0, 0) == QColor("#185A57") && background(5, 0) == QColor("#273E56"));
        REQUIRE(sheet.displayedFormat(5, 0)["color"] == "FFD685");
        REQUIRE(background(1, 0) == QColor("#DEEFE9") && background(2, 0) == background(1, 0));
        REQUIRE(background(3, 0) == QColor("#F9F1DF") && background(4, 0) == background(1, 0));
        REQUIRE(background(2, 1) == QColor("#F8D6D0") && sheet.displayedFormat(1, 1)["italic"].toBool());
        REQUIRE(sheet.displayedFormat(1, 2)["bold"].toBool());
        REQUIRE(model->index(1, 2).data().toString().contains("₽"));
        REQUIRE(model->cell(5, 2)["value"].toDouble() == 1045);
        REQUIRE(background(1, 4) == background(1, 6) && background(1, 4) != background(1, 5));
        select("sales");
        REQUIRE(reference(win.selection()) == "A1:C6");

        REQUIRE(win.openFile({}));
        select("A1");
        win.style("fill", "DDEEFF");
        auto html = new QMimeData;
        html->setHtml("<html xmlns:w='urn:schemas-microsoft-com:office:word'><body><table class='MsoTableGrid'>"
                      "<tr><td bgcolor='#CCFFDD'><b>Сумма</b></td><td>12</td><td>=1+1</td></tr></table></body></html>");
        html->setText("Сумма\t12\t=1+1");
        QApplication::clipboard()->setMimeData(html);
        win.paste();
        REQUIRE(model->cell(0, 0)["value"] == "Сумма" && sheet.format(0, 0)["fill"] == "DDEEFF");
        REQUIRE(model->cell(0, 1)["value"].toDouble() == 12 && model->cell(0, 2)["value"] == "=1+1");
        select("A3");
        win.paste("source");
        REQUIRE(sheet.format(2, 0)["fill"] == "CCFFDD" && sheet.format(2, 0)["bold"].toBool());
        auto excel = new QMimeData;
        excel->setHtml("<html xmlns:x='urn:schemas-microsoft-com:office:excel'><body><table>"
                       "<tr><td class='MsoNormal' bgcolor='#CCFFDD'><b>Дата</b></td></tr></table></body></html>");
        QApplication::clipboard()->setMimeData(excel);
        select("A4");
        win.paste();
        REQUIRE(sheet.format(3, 0)["fill"] == "CCFFDD" && sheet.format(3, 0)["bold"].toBool());
        REQUIRE(win.saveFile(tmp.filePath("Вставка из Word.xlsx")));
        REQUIRE(win.openFile({}));
        QApplication::setActiveWindow(&win);
        grid->setFocus();
        QTest::qWait(50);
        qInfo("Excel table objects, native and custom styles, filters, undo and Word clipboard separation OK");
    }
};
