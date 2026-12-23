#pragma once

class GreenSortTest {
public:
    static void run(Green &win, const QTemporaryDir &tmp) {
        REQUIRE(win.saveFile(tmp.filePath("До сортировки.xlsx")));
        REQUIRE(win.openFile({}));
        auto grid = win.grid;
        auto model = win.cells;
        REQUIRE(win.write(1, 1, Array{Array{"Заказ", "Цена", "Город"},
                                      Array{"A", 90, "Уфа"},
                                      Array{"B", 10, "Омск"},
                                      Array{"C", 90, "Пермь"},
                                      Array{"D", QJsonValue(QJsonValue::Null), "Тула"},
                                      Array{"E", 15, "Орёл"}}));
        REQUIRE(win.write(8, 1, Array{Array{"Итог", 205}}));
        auto select = [&](const QString &ref) {
            win.location->setText(ref);
            win.goTo();
        };
        auto ids = [&] {
            QString rows;
            for (int r = 2; r <= 6; ++r)
                rows += model->cell(r, 1)["value"].toString();
            return rows;
        };
        select("B3");
        win.style("bold", true);
        select("C2:C7");
        // Test the actual dialog, including the default refusal to detach
        // one column from adjacent records and the one-click expansion.
        auto sort = [&](bool descending, bool expand, bool multiple = false) {
            bool opened = false;
            QTimer timer;
            QObject::connect(&timer, &QTimer::timeout, &win, [&] {
                auto dialog = QApplication::activeModalWidget();
                if (!dialog || dialog->windowTitle() != "Сортировка диапазона")
                    return;
                timer.stop();
                auto range = dialog->findChild<QLineEdit *>("sortRange");
                auto column = dialog->findChild<QComboBox *>("sortColumn");
                auto order = dialog->findChild<QComboBox *>("sortOrder");
                auto headers = dialog->findChild<QCheckBox *>("sortHeader");
                auto extend = dialog->findChild<QPushButton *>("sortExpand");
                auto partial = dialog->findChild<QCheckBox *>("sortPartial");
                auto buttons = dialog->findChild<QDialogButtonBox *>();
                REQUIRE(range && column && order && headers && extend && partial && buttons);
                auto ok = buttons->button(QDialogButtonBox::Ok);
                REQUIRE(order->currentIndex() == int(descending));
                if (expand) {
                    REQUIRE(range->text() == "C2:C7" && !ok->isEnabled());
                    REQUIRE(partial->isVisible() && extend->isVisible());
                    partial->click();
                    REQUIRE(ok->isEnabled());
                    range->setText("D7:B1");
                    REQUIRE(!ok->isEnabled());
                    range->setText("C2:C7");
                    REQUIRE(!ok->isEnabled());
                    extend->click();
                }
                REQUIRE(range->text() == "B2:D7" && ok->isEnabled());
                REQUIRE(column->count() == 3 && column->currentData().toInt() == 2);
                REQUIRE(column->currentText().contains("Цена"));
                headers->click();
                REQUIRE(column->currentText() == "C");
                headers->click();
                REQUIRE(column->currentText().contains("Цена"));
                if (multiple) {
                    auto add = dialog->findChild<QPushButton *>("sortAdd");
                    auto table = dialog->findChild<QTableWidget *>("sortLevels");
                    auto matchCase = dialog->findChild<QCheckBox *>("sortCase");
                    REQUIRE(add && table && matchCase && add->isEnabled());
                    matchCase->click();
                    add->click();
                    auto key2 = dialog->findChild<QComboBox *>("sortColumn2");
                    auto order2 = dialog->findChild<QComboBox *>("sortOrder2");
                    REQUIRE(key2 && order2 && key2->currentData().toInt() == 1);
                    key2->setCurrentIndex(1);
                    REQUIRE(!ok->isEnabled());
                    key2->setCurrentIndex(0);
                    order2->setCurrentIndex(1);
                    REQUIRE(ok->isEnabled());
                    add->click();
                    REQUIRE(!add->isEnabled() && table->rowCount() == 3);
                    table->cellWidget(2, 2)->findChild<QToolButton *>("sortRemove")->click();
                    REQUIRE(add->isEnabled() && table->rowCount() == 2);
                    table->cellWidget(1, 2)->findChild<QToolButton *>("sortUp")->click();
                    REQUIRE(column->currentData().toInt() == 1 && order->currentIndex() == 1);
                    table->cellWidget(0, 2)->findChild<QToolButton *>("sortDown")->click();
                    REQUIRE(column->currentData().toInt() == 2 && order->currentIndex() == 0);
                    range->setText("C2:D7");
                    partial->click();
                    REQUIRE(!ok->isEnabled());
                    extend->click();
                    REQUIRE(ok->isEnabled() && key2->currentData().toInt() == 1);
                }
                opened = true;
                ok->click();
            });
            timer.start(20);
            (descending ? win.sortDescending : win.sortAscending)->click();
            REQUIRE(opened);
        };
        sort(false, true);
        REQUIRE(ids() == "BEACD");
        REQUIRE(model->cell(1, 1)["value"].toString() == "Заказ");
        REQUIRE(model->cell(2, 3)["value"].toString() == "Омск");
        REQUIRE(model->cell(6, 2)["value"].isNull());
        REQUIRE(model->sheet.format(4, 1)["bold"].toBool());
        REQUIRE(!model->sheet.format(2, 1)["bold"].toBool());
        REQUIRE(model->cell(8, 2)["value"].toDouble() == 205);
        REQUIRE(reference(win.selection()) == "B2:D7");
        win.history(false);
        REQUIRE(ids() == "ABCDE");
        win.history(true);
        REQUIRE(ids() == "BEACD");
        select("C4");
        sort(true, false);
        REQUIRE(ids() == "ACEBD");
        auto path = tmp.filePath("Сортировка.xlsx");
        REQUIRE(win.saveFile(path) && win.openFile(path));
        REQUIRE(ids() == "ACEBD");
        win.applySort(QRect(1, 2, 3, 5), 1, false, false);
        REQUIRE(ids() == "ABCDE");
        select("C4");
        sort(false, false, true);
        REQUIRE(ids() == "BECAD" && model->sheet.format(5, 1)["bold"].toBool());
        win.history(false);
        REQUIRE(ids() == "ABCDE");
        grid->hideRow(4);
        bool rejected = false;
        try {
            win.applySort(QRect(1, 1, 3, 6), 2, true, false);
        } catch (const QString &error) {
            rejected = error.contains("скрытые строки");
        }
        grid->showRow(4);
        REQUIRE(rejected && ids() == "ABCDE");
        qInfo() << "Range sort, adjacent columns, header, order, styles and round trip OK";
        REQUIRE(win.saveFile(tmp.filePath("После сортировки.xlsx")));
        REQUIRE(win.openFile({}));
        REQUIRE(win.write(0, 0, Array{Array{"Отбор", "Сумма", "Тип"},
                                     Array{"Да", 1, "Запись"},
                                     Array{"Нет", Obj{{"formula", "=40+2"}}, "Запись"},
                                     Array{"Да", 3, "Запись"}}));
        win.setFilter(QRect(0, 0, 3, 4), Array{Obj{{"column", 1}, {"values", Array{"Да"}}}});
        REQUIRE(grid->isRowHidden(2));
        auto blocked = [&](auto command) {
            bool refused = false;
            const auto before = win.info;
            try {
                command();
            } catch (const QString &error) {
                refused = error.contains("Строка 3 скрыта");
            }
            REQUIRE(refused && win.info == before);
            REQUIRE(model->cell(2, 1)["formula"].toString() == "=40+2");
            REQUIRE(model->cell(3, 1)["value"].toDouble() == 3);
        };
        select("B2:B4");
        blocked([&] { win.fillSelection(true); });
        select("B4");
        blocked([&] { win.fillSelection(true); }); // source row is hidden
        select("A2:B4");
        blocked([&] { win.fillSelection(false); });
        select("B2");
        win.copy();
        select("B2:B4");
        blocked([&] { win.paste(); }); // repeated 1x1 clipboard cell
        select("C1:C2");
        win.copy();
        select("B2");
        blocked([&] { win.paste(); });
        blocked([&] { win.paste("input"); });
        QApplication::clipboard()->setText("10\r\n20\r\n");
        blocked([&] { win.paste(); });
        blocked([&] { win.paste("values"); });
        auto html = new QMimeData;
        html->setHtml("<table><tr><td>12</td></tr><tr><td>15</td></tr></table>");
        QApplication::clipboard()->setMimeData(html);
        blocked([&] { win.paste("source"); });
        win.findTerm->setText("Запись");
        win.replaceTerm->setText("Изменено");
        win.replaceCells(true);
        REQUIRE(model->cell(1, 2)["value"].toString() == "Изменено");
        REQUIRE(model->cell(3, 2)["value"].toString() == "Изменено");
        win.reapplyFilter(true);
        REQUIRE(!grid->isRowHidden(2));
        REQUIRE(model->cell(2, 2)["value"].toString() == "Запись");
        REQUIRE(model->cell(2, 1)["formula"].toString() == "=40+2");
        REQUIRE(model->cell(2, 1)["value"].toDouble() == 42);
        qInfo() << "Hidden row protection for fill, clipboard and replace OK";
    }
};
