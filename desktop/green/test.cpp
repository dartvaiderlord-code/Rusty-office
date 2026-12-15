#include <QTest>
#define REQUIRE(expr)                                                                                        \
    do {                                                                                                     \
        if (!(expr))                                                                                         \
            qFatal("Failed: %s (%d)", #expr, __LINE__);                                                      \
    } while (false)

class GreenTest {
public:
    static void run(Green &win, const QString &examples) {
        QTemporaryDir tmp;
        REQUIRE(tmp.isValid());
        auto file = tmp.filePath("Заказы.xlsx");
        win.start({});
        win.resize(1240, 820);
        QTest::qWait(150);
        auto grid = win.grid;
        auto model = win.cells;
        REQUIRE(position("XFD1048576") == QPoint(Columns - 1, Rows - 1));
        REQUIRE(address(Rows - 1, Columns - 1) == "XFD1048576");
        REQUIRE(position("XFE1").x() < 0);
        REQUIRE(parseValue("0,35").toDouble() == 0.35);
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
        win.sheets->setCurrentIndex(0);
        REQUIRE(b1.data().toString() == "60");
        REQUIRE(win.saveFile(file));
        REQUIRE(!win.modified);
        REQUIRE(win.openFile(file));
        REQUIRE(a1.data(Qt::FontRole).value<QFont>().bold());
        REQUIRE(b1.data(Qt::EditRole).toString() == "=A1*5");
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
        grid->setCurrentIndex(d4);
        REQUIRE(win.formula->text() == "=SUM(D2:D3)");
        QTest::qWait(250);
        REQUIRE(win.grab().save("green.png"));
        qInfo() << "Green OK";
    }
};
int main(int argc, char **argv) {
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
