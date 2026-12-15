#include <QTest>
#define REQUIRE(expr)                                                                                        \
    do {                                                                                                     \
        if (!(expr))                                                                                         \
            qFatal("Failed: %s (%d)", #expr, __LINE__);                                                      \
    } while (false)

class BlueTest {
public:
    static void run(Blue &win, const QString &examples) {
        QTemporaryDir tmp;
        REQUIRE(tmp.isValid());
        auto file = tmp.filePath("Протокол.docx");
        win.start({});
        win.resize(1240, 820);
        QTest::qWait(100);
        QTest::keyClicks(win.paper, "Alpha");
        REQUIRE(win.edit->toPlainText() == "Alpha");
        REQUIRE(win.modified);
        win.edit->selectAll();
        win.bold->click();
        REQUIRE(win.edit->currentFont().bold());
        win.edit->moveCursor(QTextCursor::End);
        win.edit->insertPlainText(" — встреча");
        win.edit->append("Клиенты");
        win.list(QTextListFormat::ListDecimal);
        REQUIRE(win.saveFile(file));
        REQUIRE(!win.modified);
        REQUIRE(win.openFile(file));
        REQUIRE(win.edit->toPlainText().contains("Alpha — встреча"));
        REQUIRE(win.edit->currentFont().bold());
        REQUIRE(win.render("pdf").startsWith("%PDF-"));
        REQUIRE(win.render("png").mid(1, 3) == "PNG");
        win.edit->insertPlainText("Москва");
        REQUIRE(win.needsCopy());
        win.history(false);
        REQUIRE(!win.modified);
        QFile input(examples + "/word.json");
        REQUIRE(input.open(QIODevice::ReadOnly));
        Engine engine;
        engine.open({}, "docx");
        engine.request(QJsonDocument::fromJson(input.readAll()).object());
        auto original = tmp.filePath("Материалы к встрече.docx");
        engine.save(original);
        REQUIRE(win.openFile(original));
        REQUIRE(win.edit->toPlainText().contains("Карандаши"));
        QTest::qWait(300);
        REQUIRE(win.grab().save("blue.png"));
        win.edit->insertPlainText("Итоги. ");
        auto copy = tmp.filePath("Итоги.docx");
        REQUIRE(win.saveFile(copy));
        auto imported = readWord(engine, copy);
        REQUIRE(imported.info["tables"].toInt() == 1);
        REQUIRE(imported.info["footer"] == "Отдел снабжения");
        REQUIRE(engine.request({{"op", "text"}}).toString().contains("Итоги."));
        REQUIRE(win.openFile({}));
        REQUIRE(win.edit->toPlainText().isEmpty());
        auto data = new QMimeData;
        data->setHtml("<p><b>Копия</b> <i>текста</i><img src='file:///missing.png' /></p>");
        data->setText("Копия текста");
        QApplication::clipboard()->setMimeData(data);
        win.edit->paste();
        REQUIRE(win.edit->toPlainText() == "Копия текста");
        REQUIRE(win.edit->document()->begin().begin().fragment().charFormat().font().bold());
        win.history(false);
        REQUIRE(win.edit->toPlainText().isEmpty());
        win.edit->plainPaste();
        REQUIRE(!win.edit->currentFont().bold());
        win.edit->moveCursor(QTextCursor::End);
        QTest::keyClick(win.paper, Qt::Key_Return, Qt::ControlModifier);
        REQUIRE(win.edit->textCursor().blockFormat().pageBreakPolicy() & QTextFormat::PageBreak_AlwaysBefore);
        auto doc = win.edit->document();
        auto setup = documentPage(doc);
        setup["orientation"] = "landscape";
        setup["page_numbers"] = true;
        setDocumentPage(doc, setup);
        REQUIRE(win.edit->width() > 1000);
        win.history(false);
        REQUIRE(win.edit->width() < 1000);
        win.history(true);
        auto pages = tmp.filePath("Страницы.docx");
        REQUIRE(win.saveFile(pages));
        REQUIRE(win.openFile(pages));
        REQUIRE(documentPage(doc)["orientation"] == "landscape");
        REQUIRE(documentPage(doc)["page_numbers"].toBool());
        REQUIRE(doc->lastBlock().blockFormat().pageBreakPolicy() & QTextFormat::PageBreak_AlwaysBefore);
        win.edit->moveCursor(QTextCursor::End);
        win.edit->paste();
        REQUIRE(win.saveFile(tmp.filePath("Копия.docx")));
        REQUIRE(win.render("png", 1).mid(1, 3) == "PNG");
        qInfo() << "Blue OK";
    }
};
int main(int argc, char **argv) {
    QApplication app(argc, argv);
    configureApp(app, "Blue");
    Blue window;
    BlueTest::run(window, app.arguments().at(1));
}
