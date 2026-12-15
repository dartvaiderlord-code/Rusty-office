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
        win.togglePages(true);
        QTest::qWait(70);
        REQUIRE(!win.modified);
        REQUIRE(doc->pageSize().height() == win.edit->pageHeight);
        REQUIRE(doc->pageCount() == 2);
        REQUIRE(win.edit->height() >= win.edit->pageHeight * 2);
        win.edit->moveCursor(QTextCursor::End);
        REQUIRE(win.edit->currentPage() == 2);
        win.togglePages(false);
        QTest::qWait(50);
        REQUIRE(doc->pageSize().height() < 0);
        REQUIRE(!win.modified);
        win.togglePages(true);
        QTest::qWait(50);
        REQUIRE(doc->pageCount() == 2);
        win.edit->moveCursor(QTextCursor::End);
        win.edit->paste();
        REQUIRE(win.saveFile(tmp.filePath("Копия.docx")));
        REQUIRE(win.render("png", 1).mid(1, 3) == "PNG");
        REQUIRE(win.openFile({}));
        auto insertEquation = [&](QString latex) {
            QTimer::singleShot(30, &win, [&, latex] {
                auto dialog = QApplication::activeModalWidget();
                REQUIRE(dialog && dialog->objectName() == "equationEditor");
                auto field = dialog->findChild<QLineEdit *>("latex");
                REQUIRE(field);
                field->setText(latex);
                QTest::keyClick(field, Qt::Key_Return);
            });
        };
        win.edit->insertPlainText("Формула ");
        insertEquation(R"(\frac{a}{b}+\sqrt{x^2+1})");
        win.equation(win.edit->textCursor());
        auto math = equations::nearby(win.edit->textCursor());
        REQUIRE(!math.isNull());
        REQUIRE(math.charFormat().stringProperty(equations::MathML).contains("<mfrac>"));
        insertEquation(R"(\frac{a}{c})");
        win.equation(math);
        win.edit->insertPlainText(" в строке");
        auto equationsFile = tmp.filePath("Формулы.docx");
        REQUIRE(win.saveFile(equationsFile));
        REQUIRE(win.openFile(equationsFile));
        REQUIRE(win.edit->toPlainText().endsWith(" в строке"));
        auto cursor = win.edit->textCursor();
        cursor.setPosition(8);
        math = equations::nearby(cursor);
        REQUIRE(!math.isNull());
        REQUIRE(math.charFormat().stringProperty(equations::Source).contains("{c}"));
        win.edit->setTextCursor(math);
        win.edit->copy();
        REQUIRE(QApplication::clipboard()->text().contains("frac"));
        win.edit->moveCursor(QTextCursor::End);
        win.edit->paste();
        REQUIRE(win.edit->toPlainText().count(QChar::ObjectReplacementCharacter) == 2);
        win.history(false);
        REQUIRE(!win.modified);
        QFile expr(examples + "/equations.json");
        REQUIRE(expr.open(QIODevice::ReadOnly));
        engine.open({}, "docx");
        engine.request(QJsonDocument::fromJson(expr.readAll()).object());
        auto example = tmp.filePath("Уравнения.docx");
        engine.save(example);
        REQUIRE(win.openFile(example));
        REQUIRE(win.edit->toPlainText().count(QChar::ObjectReplacementCharacter) == 6);
        QTest::qWait(300);
        REQUIRE(win.grab().save("equations.png"));
        win.edit->insertPlainText("Задание. ");
        auto output = tmp.filePath("Уравнения-копия.docx");
        REQUIRE(win.saveFile(output));
        REQUIRE(win.openFile(output));
        REQUIRE(win.edit->toPlainText().count(QChar::ObjectReplacementCharacter) == 6);
        REQUIRE(win.render("pdf").startsWith("%PDF-"));
        REQUIRE(win.openFile({}));
        auto html = new QMimeData;
        html->setText("Текст");
        html->setHtml("<b>Текст</b>");
        QApplication::clipboard()->setMimeData(html);
        auto insertViaMenu = [&](QString label) {
            std::unique_ptr<QMenu> menu(win.edit->buildMenu({0, 0}));
            for (auto action : menu->actions())
                if (action->text().startsWith(label)) {
                    REQUIRE(action->isEnabled());
                    action->trigger();
                    return;
                }
            qFatal("Missing action");
        };
        insertViaMenu("Вставить с оформлением");
        REQUIRE(doc->begin().begin().fragment().charFormat().font().bold());
        win.history(false);
        insertViaMenu("Вставить без оформления");
        REQUIRE(win.edit->toPlainText() == "Текст");
        REQUIRE(!doc->begin().begin().fragment().charFormat().font().bold());
        win.edit->selectAll();
        win.activateWindow();
        win.paper->focusEditor();
        QTest::qWait(60);
        QTest::keyClick(win.paper, Qt::Key_1, Qt::ControlModifier | Qt::AltModifier);
        REQUIRE(doc->begin().begin().fragment().charFormat().font().bold());
        REQUIRE(win.edit->currentFont().bold());
        REQUIRE(win.edit->fontPointSize() == 22);
        auto menu = win.findChild<QMenu *>("styles");
        REQUIRE(menu);
        QSettings().remove("styles/personal");
        menu->aboutToShow();
        auto save = menu->actions().last();
        REQUIRE(save->text().startsWith("Сохранить текущий"));
        QTimer::singleShot(40, &win, [] {
            auto dialog = qobject_cast<QInputDialog *>(QApplication::activeModalWidget());
            REQUIRE(dialog);
            dialog->setTextValue("Шаблон");
            dialog->accept();
        });
        save->trigger();
        REQUIRE(QSettings().value("styles/personal").toMap().contains("Шаблон"));
        menu->aboutToShow();
        auto findAction = [&](QString text) {
            for (auto action : menu->actions())
                if (action->text() == text)
                    return action;
            qFatal("Missing style");
        };
        findAction("Обычный")->trigger();
        REQUIRE(!win.edit->currentFont().bold());
        findAction("Шаблон")->trigger();
        REQUIRE(win.edit->fontPointSize() == 22);
        auto remove = findAction("Удалить свой стиль")->menu();
        REQUIRE(remove);
        remove->actions().first()->trigger();
        REQUIRE(QSettings().value("styles/personal").toMap().isEmpty());
        win.edit->selectAll();
        win.edit->insertPlainText(
            QString("Абзац для автоматического переноса на новую страницу.\n").repeated(100));
        QTest::qWait(150);
        REQUIRE(doc->pageCount() >= 2);
        REQUIRE(win.edit->currentPage() > 1);
        auto pos = win.edit->textCursor().position();
        win.togglePages(false);
        win.togglePages(true);
        REQUIRE(win.edit->textCursor().position() == pos);
        REQUIRE(doc->pageCount() >= 2);
        qInfo() << "Blue OK";
    }
};
int main(int argc, char **argv) {
    QTemporaryDir settings;
    REQUIRE(settings.isValid());
    qputenv("XDG_CONFIG_HOME", settings.path().toUtf8());
    QApplication app(argc, argv);
    configureApp(app, "Blue");
    Blue window;
    BlueTest::run(window, app.arguments().at(1));
}
