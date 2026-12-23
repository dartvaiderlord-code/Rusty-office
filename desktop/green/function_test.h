#pragma once

class GreenFunctionsTest {
public:
    static void run(Green &win, const QTemporaryDir &tmp) {
        using namespace Functions;
        REQUIRE(catalog().size() >= 150);
        for (const auto &spec : catalog()) {
            REQUIRE(lookup(spec.russian) == &spec && lookup(spec.english) == &spec);
            REQUIRE(!spec.description.isEmpty() && !spec.category.isEmpty());
            REQUIRE(spec.repeat <= spec.parameters.size());
        }
        REQUIRE(lookup("счетесли")->english == "COUNTIF");
        REQUIRE(lookup("_xlfn.XLOOKUP")->english == "XLOOKUP");
        REQUIRE(lookup("SUMIFS")->matches("сумма по нескольким условиям"));
        REQUIRE(context("=ЕСЛИ(2,5>1;СУММ(1;2);", 999).argument == 2);
        REQUIRE(context("=IF(\"a,b\",SUM(", 999).call == lookup("sum"));
        REQUIRE(context("=IF(\"S", 999).literal);
        REQUIRE(context("=IF('ВПР", 999).literal);
        REQUIRE(context("=SUM(Таблица[SU", 999).literal);
        bool ok = false;
        auto nested = arguments("A1>4,\"x,y\",SUM(1,2)", &ok);
        REQUIRE(ok && nested.size() == 3 && nested.last() == "SUM(1,2)");

        REQUIRE(win.openFile({}));
        QApplication::setActiveWindow(&win);
        win.grid->setFocus();
        QTest::qWait(50);
        auto grid = win.grid;
        auto model = win.cells;
        auto select = [&](const QString &address) {
            win.location->setText(address);
            win.goTo();
        };
        REQUIRE(win.write(0, 0, Array{Array{"Отдел", "Доля", "Продажи"}, Array{"Розница", .25, 100},
                                      Array{"Опт", .75, 300}}));
        select("B2:B3");
        win.style("number_format", 10);
        select("C2:C3");
        win.style("number_format_code", "0.00 \"руб.\"");
        select("D2");
        QTest::keyClick(grid, Qt::Key_Equal);
        QTest::keyClicks(win.formula, "su");
        auto choices = win.assist->findChild<QTreeWidget *>("functionMatches");
        REQUIRE(choices && choices->isVisible() && choices->topLevelItemCount() > 2);
        REQUIRE(win.grab().save("green-complete.png"));
        QTest::keyClick(win.formula, Qt::Key_Down);
        QTest::keyClick(win.formula, Qt::Key_Up);
        QTest::keyClicks(win.formula, "m");
        QTest::keyClick(win.formula, Qt::Key_Tab);
        REQUIRE(win.formula->text() == "=SUM(" && win.assist->isVisible());
        REQUIRE(win.assist->findChild<QLabel *>()->text().contains("<u>Число</u>"));
        QTest::keyClicks(win.formula, "C2:C3)");
        QTest::keyClick(win.formula, Qt::Key_Return);
        REQUIRE(model->cell(1, 3)["value"].toDouble() == 400);
        select("D3");
        QTest::keyClick(grid, Qt::Key_Equal);
        win.formula->insert("сумм");
        QTest::keyClick(win.formula, Qt::Key_Tab);
        REQUIRE(win.formula->text() == "=СУММ(");
        QTest::keyClicks(win.formula, "A1");
        QTest::keyClick(win.formula, Qt::Key_F4);
        REQUIRE(win.formula->text() == "=СУММ($A$1");
        QTest::keyClick(win.formula, Qt::Key_Escape);
        REQUIRE(!win.formulaPending);
        QTest::keyClick(grid, Qt::Key_Equal);
        QTest::keyClicks(win.formula, "IF(A1=1,");
        QTest::keyClicks(win.formula, "su");
        QTest::keyClick(win.formula, Qt::Key_Escape);
        REQUIRE(win.formulaPending && !win.assist->isVisible());
        QTest::keyClick(win.formula, Qt::Key_Escape);
        REQUIRE(!win.formulaPending);

        QTimer::singleShot(30, &win, [] {
            auto dialog = QApplication::activeModalWidget();
            REQUIRE(dialog && dialog->objectName() == "functionDialog");
            auto search = dialog->findChild<QLineEdit *>("functionSearch");
            auto category = dialog->findChild<QComboBox *>("functionCategory");
            auto list = dialog->findChild<QListWidget *>("functionList");
            REQUIRE(search && category && list);
            category->setCurrentText("Логика");
            search->setText("СУММ");
            REQUIRE(!list->count());
            category->setCurrentIndex(0);
            search->setText("среднее арифметическое");
            REQUIRE(list->count() >= 1);
            search->setText("срзнач");
            REQUIRE(list->currentItem()->data(Qt::UserRole).toString() == "AVERAGE");
            auto first = dialog->findChild<QLineEdit *>("functionArg1");
            first->setFocus();
            QTest::keyClicks(first, "C2:C3");
            QTest::keyClick(first, Qt::Key_F4);
            REQUIRE(first->text() == "$C$2:$C$3");
            REQUIRE(dialog->findChild<QLineEdit *>("functionPreview")->text() == "=AVERAGE($C$2:$C$3)");
            REQUIRE(dialog->grab().save("green-functions.png"));
            dialog->findChild<QPushButton *>("insertFunction")->click();
        });
        QTest::keyClick(grid, Qt::Key_F3, Qt::ShiftModifier);
        REQUIRE(win.formulaPending && win.formula->text() == "=AVERAGE($C$2:$C$3)");
        QTest::keyClick(win.formula, Qt::Key_Return);
        REQUIRE(model->cell(2, 3)["value"].toDouble() == 200);
        QTimer::singleShot(30, &win, [] {
            auto dialog = QApplication::activeModalWidget();
            REQUIRE(dialog && dialog->findChild<QLineEdit *>("functionArg1")->text() == "$C$2:$C$3");
            QTest::keyClick(dialog, Qt::Key_Escape);
        });
        win.findChild<QToolButton *>("insertFx")->click();
        REQUIRE(!win.formulaPending && model->cell(2, 3)["value"].toDouble() == 200);
        qInfo() << "Function catalog, autocomplete, argument hints, F4, insert and cancel OK";

        select("A1:C3");
        QApplication::setActiveWindow(&win);
        grid->setFocus();
        QTest::qWait(50);
        REQUIRE(grid->hasFocus());
        QTimer::singleShot(30, &win, [] {
            auto dialog = QApplication::activeModalWidget();
            REQUIRE(dialog && dialog->objectName() == "tableFormatDialog");
            auto range = dialog->findChild<QLineEdit *>("tableRange");
            auto apply = dialog->findChild<QDialogButtonBox *>()->buttons().last();
            for (auto button : dialog->findChild<QDialogButtonBox *>()->buttons())
                if (button->text() == "Применить")
                    apply = button;
            REQUIRE(range->text() == "A1:C3");
            range->setText("B2:A1");
            REQUIRE(!apply->isEnabled());
            range->setText("A1:C3");
            auto header = dialog->findChild<QCheckBox *>("tableHeader");
            auto bands = dialog->findChild<QCheckBox *>("tableBands");
            header->click();
            bands->click();
            REQUIRE(!apply->isEnabled());
            header->click();
            bands->click();
            dialog->findChild<QToolButton *>("tableStyle1")->click();
            REQUIRE(apply->isEnabled());
            REQUIRE(dialog->grab().save("green-table.png"));
            apply->click();
        });
        QTest::keyClick(grid, Qt::Key_T, Qt::ControlModifier);
        REQUIRE(model->sheet.format(0, 0)["fill"] == "156489");
        REQUIRE(model->sheet.format(0, 0)["bold"].toBool());
        REQUIRE(model->sheet.format(1, 0)["fill"] == "DEEFF8");
        REQUIRE(model->sheet.format(2, 0)["fill"].toString().isEmpty());
        REQUIRE(model->sheet.format(1, 1)["number_format"].toInt() == 10);
        REQUIRE(model->sheet.format(2, 2)["number_format_code"] == "0.00 \"руб.\"");
        win.history(false);
        REQUIRE(model->sheet.format(0, 0)["fill"].toString().isEmpty());
        win.history(true);
        const auto path = tmp.filePath("Оформление.xlsx");
        REQUIRE(win.saveFile(path));
        REQUIRE(win.openFile(path));
        REQUIRE(model->sheet.format(1, 1)["fill"] == "DEEFF8");
        REQUIRE(model->sheet.format(1, 1)["number_format"].toInt() == 10);
        REQUIRE(model->cell(2, 3)["value"].toDouble() == 200);
        REQUIRE(win.openFile({}));
        QApplication::setActiveWindow(&win);
        win.grid->setFocus();
        QTest::qWait(50);
        qInfo() << "Table palette, range checks, header, stripes, numeric formats and reopen OK";
    }
};
