#pragma once

class GreenStructureTest {
public:
    static void run(Green &win, const QTemporaryDir &tmp) {
        auto model = win.cells;
        auto select = [&](const QString &ref) {
            win.location->setText(ref);
            win.goTo();
        };
        REQUIRE(win.write(0, 0, Array{Array{"Город", "Месяц", "Число"},
                                      Array{"Казань", "Январь", 2},
                                      Array{"Москва", "Январь", 1},
                                      Array{"Москва", "Февраль", 4},
                                      Array{"Казань", "Январь", 5}}));
        REQUIRE(win.write(6, 2, Array{Array{Obj{{"formula", "=SUM(C2:C5)"}}}}));
        select("B2:C3");
        win.shiftCells(true, false);
        REQUIRE(reference(win.selection()) == "B2:C3");
        REQUIRE(model->cell(3, 0)["value"].toString() == "Казань");
        REQUIRE(model->cell(8, 2)["formula"].toString() == "=SUM(C4:C7)");
        win.shiftCells(false, false);
        REQUIRE(model->cell(8, 4)["formula"].toString() == "=SUM(E4:E7)");
        REQUIRE(model->cell(3, 4)["value"].toDouble() == 2);
        win.history(false);
        REQUIRE(model->cell(8, 2)["formula"].toString() == "=SUM(C4:C7)");
        win.history(true);
        REQUIRE(model->cell(8, 4)["formula"].toString() == "=SUM(E4:E7)");
        select("B1:C1048576");
        win.shiftShortcut(true);
        select("A2:XFD3");
        win.shiftShortcut(true);
        REQUIRE(model->cell(6, 2)["formula"].toString() == "=SUM(C2:C5)");
        REQUIRE(model->cell(6, 2)["value"].toDouble() == 12);
        select("B2");
        REQUIRE(win.dataArea() == QRect(0, 0, 3, 5));
        const auto source = model->sheet.name;
        const QString output = "Итоги";
        bool opened = false;
        QTimer timer;
        QObject::connect(&timer, &QTimer::timeout, &win, [&] {
            auto dialog = QApplication::activeModalWidget();
            if (!dialog || !dialog->findChild<QLineEdit *>("pivotTarget"))
                return;
            timer.stop();
            auto name = dialog->findChild<QLineEdit *>("pivotTarget");
            auto rows = dialog->findChild<QComboBox *>("pivotRow");
            auto columns = dialog->findChild<QComboBox *>("pivotColumn");
            auto value = dialog->findChild<QComboBox *>("pivotValue");
            auto fn = dialog->findChild<QComboBox *>("pivotFunction");
            auto buttons = dialog->findChild<QDialogButtonBox *>();
            REQUIRE(rows && columns && value && fn && buttons);
            auto ok = buttons->button(QDialogButtonBox::Ok);
            REQUIRE(rows->currentData().toInt() == 1 && columns->currentData().toInt() == 2);
            REQUIRE(value->currentData().toInt() == 3 && fn->currentData().toString() == "sum");
            name->setText(source);
            REQUIRE(!ok->isEnabled());
            name->setText(output);
            columns->setCurrentIndex(1);
            REQUIRE(!ok->isEnabled());
            columns->setCurrentIndex(2);
            REQUIRE(ok->isEnabled());
            opened = true;
            ok->click();
        });
        timer.start(20);
        win.createPivot();
        REQUIRE(opened && model->sheet.name == output);
        REQUIRE(model->cell(2, 1)["value"].toDouble() == 7);
        REQUIRE(model->cell(4, 3)["value"].toDouble() == 12);
        win.history(false);
        REQUIRE(model->sheet.name == source && win.sheets->count() == 1);
        win.history(true);
        REQUIRE(win.sheets->count() == 2);
        const auto file = tmp.filePath("Сводная.xlsx");
        REQUIRE(win.saveFile(file));
        REQUIRE(win.openFile(file));
        win.sheets->setCurrentIndex(1);
        REQUIRE(model->sheet.name == output && model->cell(4, 3)["value"].toDouble() == 12);
        REQUIRE(win.openFile({}));
    }
};
