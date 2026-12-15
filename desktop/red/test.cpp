#include "window.h"
#include <QtTest>
#define REQUIRE(expr)                                                                                        \
    do {                                                                                                     \
        if (!(expr))                                                                                         \
            qFatal("Failed: %s (%d)", #expr, __LINE__);                                                      \
    } while (false)

namespace Red {
class RedTest {
public:
    static void run(const QString &examples, QString root) {
        Options options = Options::load();
        REQUIRE(!options.useCache);
        auto word = examples + "/example-equations.docx", sheet = examples + "/example-orders.xlsx";
        auto input = root + "/Документ с пробелами.docx";
        auto book = root + "/Таблица.xlsx";
        REQUIRE(QFile::copy(word, input));
        REQUIRE(QFile::copy(sheet, book));
        QFile original(input);
        REQUIRE(original.open(QIODevice::ReadOnly));
        auto bytes = original.readAll();
        original.close();
        Window win;
        win.resize(1160, 810);
        win.show();
        QTest::qWait(100);
        REQUIRE(win.grab().save("welcome.png"));
        QSignalSpy opened(&win, &Window::ready);
        auto wait = [&] {
            for (int i = 0; i < 600 && !opened.count() && win.result.error.isEmpty(); ++i)
                QTest::qWait(25);
            if (!win.result.error.isEmpty())
                qFatal("%s", qPrintable(win.result.error));
            REQUIRE(opened.count() == 1);
            opened.clear();
            REQUIRE(win.result.pdf.startsWith("%PDF-"));
            for (int i = 0; i < 300 && !win.reader->hasImage(0); ++i)
                QTest::qWait(20);
            REQUIRE(win.reader->hasImage(0));
            QTest::qWait(100);
            qInfo() << "PDF ms" << win.result.milliseconds << "cached" << win.result.cached;
        };
        win.open(input);
        wait();
        REQUIRE(!win.result.cached);
        auto reader = win.reader;
        auto viewport = reader->viewport();
        auto clipboard = QApplication::clipboard();
        auto checkText = [&](QString text) {
            for (int i = 0; i < 80 && clipboard->text() != text; ++i)
                QTest::qWait(15);
            if (clipboard->text() != text)
                qFatal("Expected '%s', got '%s'", qPrintable(text), qPrintable(clipboard->text().left(200)));
            REQUIRE(win.toast->isVisible());
            REQUIRE(win.toast->property("success").toBool());
            REQUIRE(win.toast->text().contains("Текст скопирован"));
        };
        auto locate = [&](const QString &word, int index, double fraction) {
            for (int i = 0; i < 100 && !reader->layers.contains(0); ++i)
                QTest::qWait(20);
            auto text = reader->layers.object(0);
            REQUIRE(text);
            int start = text->text.indexOf(word);
            if (start < 0)
                qFatal("Missing word '%s' in '%s'", qPrintable(word), qPrintable(text->text.left(220)));
            const auto &glyph =
                *std::find_if(text->glyphs.cbegin(), text->glyphs.cend(),
                              [&](const TextLayer::Glyph &g) { return g.offset == start + index; });
            auto box = glyph.box;
            auto origin = reader->boxes[0].topLeft() - QPoint(reader->horizontalScrollBar()->value(),
                                                              reader->verticalScrollBar()->value());
            auto pos =
                origin +
                (QPointF(box.left() + box.width() * fraction, box.center().y()) * reader->scale).toPoint();
            REQUIRE(viewport->rect().contains(pos));
            return pos;
        };
        auto drag = [&](QPoint a, QPoint b) {
            QTest::mousePress(viewport, Qt::LeftButton, {}, a);
            QTest::mouseMove(viewport, b);
            QTest::mouseRelease(viewport, Qt::LeftButton, {}, b);
            REQUIRE(reader->hasSelection());
        };
        REQUIRE(win.layoutMode == Layout::Standard && win.panels->isVisible() && win.footer->isVisible());
        REQUIRE(reader->percent() == 100);
        const auto first = locate("Квадратное", 0, 0.12), last = locate("уравнение", 8, 0.87);
        clipboard->setText("sentinel");
        drag(first, last);
        QTest::qWait(60);
        REQUIRE(clipboard->text() == "sentinel");
        QTest::mouseClick(viewport, Qt::RightButton, {}, last);
        checkText("Квадратное уравнение");
        QTest::qWait(80);
        REQUIRE(win.grab().save("red-word.png"));
        QTest::qWait(1800);
        REQUIRE(!win.toast->isVisible());
        drag(locate("Квадратное", 5, 0.9), locate("Квадратное", 1, 0.1));
        QTest::keyClick(reader, Qt::Key_C, Qt::ControlModifier);
        checkText("вадра");
        QTest::mouseDClick(viewport, Qt::LeftButton, {}, last);
        QTest::mouseRelease(viewport, Qt::LeftButton, {}, last);
        reader->zoomBy(1);
        QTest::keyClick(reader, Qt::Key_C, Qt::ControlModifier);
        checkText("уравнение");
        reader->clearSelection();
        reader->actualSize();
        QTest::keyClick(reader, Qt::Key_F8);
        REQUIRE(win.layoutMode == Layout::Reading && !win.panels->isVisible());
        REQUIRE(!reader->navigation->isVisible() && !win.footer->isVisible());
        QTest::keyClick(reader, Qt::Key_F8);
        REQUIRE(win.layoutMode == Layout::Standard && win.panels->isVisible());
        auto configure = [&](int zoom, Layout mode, QKeySequence shortcut) {
            QTimer::singleShot(100, [&] {
                auto dlg = qobject_cast<QDialog *>(QApplication::activeModalWidget());
                REQUIRE(dlg);
                auto spin = dlg->findChild<QSpinBox *>("initialZoom");
                auto type = dlg->findChild<QComboBox *>("zoomType");
                auto key = dlg->findChild<QKeySequenceEdit *>("readingKey");
                auto choice = dlg->findChild<QPushButton *>("mode" + QString::number(int(mode)));
                REQUIRE(spin && type && key && choice);
                type->setCurrentIndex(zoom > 0 ? 0 : 1 - zoom);
                if (zoom > 0)
                    spin->setValue(zoom);
                choice->click();
                key->setKeySequence(shortcut);
                dlg->findChild<QDialogButtonBox *>()->button(QDialogButtonBox::Save)->click();
            });
            win.settings();
            // The offscreen Qt plugin has no window manager to restore focus.
            QApplication::setActiveWindow(&win);
            auto stored = ViewPrefs::load();
            REQUIRE(stored.zoom == zoom && stored.layout == mode && stored.key == shortcut);
        };
        REQUIRE(!ViewPrefs::valid(QKeySequence("Ctrl+C")));
        REQUIRE(!ViewPrefs::valid(QKeySequence(Qt::Key_Escape)));
        configure(125, Layout::Reading, QKeySequence("Ctrl+R"));
        REQUIRE(reader->percent() == 125 && win.layoutMode == Layout::Reading);
        win.open(input);
        wait();
        REQUIRE(reader->percent() == 125 && win.layoutMode == Layout::Reading);
        QTest::keyClick(reader, Qt::Key_R, Qt::ControlModifier);
        REQUIRE(win.layoutMode == Layout::Standard);
        QTest::keyClick(reader, Qt::Key_R, Qt::ControlModifier);
        REQUIRE(win.layoutMode == Layout::Reading);
        QTest::keyClick(reader, Qt::Key_Escape);
        REQUIRE(win.layoutMode == Layout::Standard);
        configure(0, Layout::Compact, Qt::Key_F9);
        win.open(input);
        wait();
        REQUIRE(reader->mode == Reader::Width && win.layoutMode == Layout::Compact);
        REQUIRE(win.pull->isVisible() && !win.panels->isVisible());
        const auto size = viewport->size();
        const int zoom = reader->percent();
        QTest::mouseClick(win.pull, Qt::LeftButton);
        REQUIRE(win.panels->isVisible() && win.pinned);
        REQUIRE(viewport->size() == size && reader->percent() == zoom);
        QTest::mouseClick(win.pull, Qt::LeftButton);
        REQUIRE(!win.panels->isVisible());
        QEvent entered(QEvent::Enter);
        QApplication::sendEvent(win.edge, &entered);
        REQUIRE(win.panels->isVisible() && !win.pinned);
        QCursor::setPos(viewport->mapToGlobal(viewport->rect().center()));
        QEvent left(QEvent::Leave);
        QApplication::sendEvent(win.panels, &left);
        QTest::qWait(700);
        REQUIRE(!win.panels->isVisible());
        QTest::keyClick(reader, Qt::Key_F9);
        REQUIRE(win.layoutMode == Layout::Reading && !win.pull->isVisible());
        QTest::qWait(2700);
        REQUIRE(win.grab().save("red-reading.png"));
        QTest::keyClick(reader, Qt::Key_F9);
        REQUIRE(win.layoutMode == Layout::Compact && win.pull->isVisible());
        QTest::qWait(250);
        REQUIRE(win.grab().save("red-compact.png"));
        configure(-1, Layout::Standard, Qt::Key_F8);
        win.open(input);
        wait();
        REQUIRE(reader->mode == Reader::Whole && win.layoutMode == Layout::Standard);
        configure(100, Layout::Standard, Qt::Key_F8);
        win.open(input);
        wait();
        REQUIRE(reader->percent() == 100 && !reader->hasSelection());

        win.reader->setMode(Reader::Whole);
        win.reader->zoomBy(1);
        win.reader->actualSize();
        REQUIRE(win.reader->percent() == 100);
        win.searchPanel(true);
        win.search->setText("уравнение");
        QTest::keyClick(win.search, Qt::Key_Return);
        QTest::qWait(250);
        REQUIRE(win.matches->text().contains("из"));
        win.searchPanel(false);
        win.reader->copyPage();
        QTest::qWait(150);
        REQUIRE(QApplication::clipboard()->text().contains("уравнение"));
        win.open(input);
        wait();
        REQUIRE(win.result.cached);
        win.reader->setMode(Reader::Width);
        win.open("pages.docx");
        wait();
        REQUIRE(win.reader->pageCount() == 2);
        REQUIRE(reader->percent() == 100);
        QTest::keyClick(reader, Qt::Key_A, Qt::ControlModifier);
        REQUIRE(reader->hasSelection());
        QTest::keyClick(reader, Qt::Key_C, Qt::ControlModifier);
        QTest::qWait(250);
        REQUIRE(clipboard->text().contains("Карандаши") && clipboard->text().contains("Проверка поставки"));
        reader->clearSelection();
        REQUIRE(win.reader->verticalScrollBar()->value() == 0);
        QTest::keyClick(win.reader, Qt::Key_End);
        REQUIRE(win.reader->currentPage() == 1 && win.number->value() == 2);
        QTest::keyClick(win.reader, Qt::Key_Home);
        REQUIRE(win.reader->currentPage() == 0);
        win.open(book);
        wait();
        REQUIRE(win.result.office);
        REQUIRE(reader->percent() == 100 && !reader->hasSelection());
        auto cell = locate("Январь", 2, 0.4);
        QTest::mouseDClick(viewport, Qt::LeftButton, {}, cell);
        QTest::mouseRelease(viewport, Qt::LeftButton, {}, cell);
        QTest::mouseClick(viewport, Qt::RightButton, {}, cell);
        checkText("Январь");
        REQUIRE(win.grab().save("red-excel.png"));
        win.open(book);
        wait();
        REQUIRE(win.result.cached && win.result.office);
        REQUIRE(QDir(root).entryList({"*.pdf"}, QDir::Files).isEmpty());
        REQUIRE(!QDir(root + "/.rusty-office").exists());
        auto dir = QStandardPaths::writableLocation(QStandardPaths::CacheLocation) + "/pdf";
        REQUIRE(!QDir(dir).exists());
        REQUIRE(original.open(QIODevice::ReadOnly));
        REQUIRE(original.readAll() == bytes);
        original.close();
        QTimer::singleShot(100, [&] {
            auto dlg = qobject_cast<QDialog *>(QApplication::activeModalWidget());
            REQUIRE(dlg);
            auto toggle = dlg->findChild<QCheckBox *>("memoryOnly");
            REQUIRE(toggle && toggle->isChecked());
            REQUIRE(dlg->grab().save("red-settings.png"));
            toggle->click();
            dlg->accept();
        });
        win.settings();
        REQUIRE(Options::load().useCache);
        win.open(input);
        wait();
        REQUIRE(!win.result.cached);
        win.open(input);
        wait();
        REQUIRE(win.result.cached);
        auto files = QDir(dir).entryList({"*.pdf"}, QDir::Files);
        REQUIRE(files.size() == 1);
        auto cache = dir + "/" + files[0];
        REQUIRE(!(QFileInfo(cache).permissions() & (QFile::ReadGroup | QFile::ReadOther)));
        REQUIRE(writePrivate(cache, "%PDF-corrupt"));
        win.open(input);
        wait();
        REQUIRE(!win.result.cached);
        REQUIRE(writePrivate(input, "not a document"));
        auto bad = convert(input, Options::load());
        REQUIRE(!bad.error.isEmpty() && bad.pdf.isEmpty());
        REQUIRE(writePrivate(input, bytes));
        QTimer::singleShot(100, [&] {
            auto dlg = qobject_cast<QDialog *>(QApplication::activeModalWidget());
            REQUIRE(dlg);
            auto toggle = dlg->findChild<QCheckBox *>("memoryOnly");
            REQUIRE(toggle && !toggle->isChecked());
            toggle->click();
            dlg->accept();
        });
        win.settings();
        REQUIRE(!Options::load().useCache);
        REQUIRE(QDir(dir).entryList({"*.pdf"}, QDir::Files).isEmpty());
        options.compatibleWord = true;
        auto alt = convert(input, options);
        if (!alt.error.isEmpty())
            qFatal("%s", qPrintable(alt.error));
        REQUIRE(alt.office && alt.pdf.startsWith("%PDF-"));
        for (auto path : {input, book}) {
            bool excel = path == book;
            auto tool = QStandardPaths::findExecutable("libreoffice");
            auto profile = "-env:UserInstallation=" + QUrl::fromLocalFile(root + "/profile").toString();
            REQUIRE(QProcess::execute(tool, {profile, "--headless", "--convert-to", excel ? "xls" : "doc",
                                             "--outdir", root, path}) == 0);
            auto old = path.left(path.size() - 1);
            REQUIRE(QFile::exists(old));
            REQUIRE(!convert(old, Options{}).error.isEmpty());
            Options trusted;
            trusted.legacyTrusted = true;
            auto imported = convert(old, trusted);
            if (!imported.error.isEmpty())
                qFatal("%s", qPrintable(imported.error));
            REQUIRE(imported.pdf.startsWith("%PDF-"));
        }
        options.destination = Destination::Program;
        options.program = root + "/viewer";
        win.options = options;
        win.options.compatibleWord = false;
        win.open(input);
        wait();
        REQUIRE(win.notice->isVisible());
        REQUIRE(writePrivate(options.program, "#!/bin/sh\nhead -c5 \"$1\" > \"$HOME/signature\"\nprintf '%s' "
                                              "\"$1\" > \"$HOME/temp-path\"\nsleep 1.1\n"));
        REQUIRE(QFile::setPermissions(options.program, QFile::ReadOwner | QFile::ExeOwner));
        REQUIRE(handoff(options, alt.pdf).isEmpty());
        QTest::qWait(300);
        QFile signature(root + "/signature");
        REQUIRE(signature.open(QIODevice::ReadOnly) && signature.readAll() == "%PDF-");
        QFile path(root + "/temp-path");
        REQUIRE(path.open(QIODevice::ReadOnly));
        auto tmp = QString::fromUtf8(path.readAll());
        REQUIRE(QFile::exists(tmp) && !tmp.startsWith(root + "/Документ"));
        QTest::qWait(1200);
        REQUIRE(!QFile::exists(tmp));
        qInfo() << "Red OK";
    }
};
} // namespace Red
int main(int argc, char **argv) {
    QTemporaryDir tmp;
    REQUIRE(tmp.isValid());
    qputenv("HOME", tmp.path().toUtf8());
    qputenv("XDG_CACHE_HOME", tmp.filePath("cache").toUtf8());
    qputenv("XDG_CONFIG_HOME", tmp.filePath("config").toUtf8());
    QApplication app(argc, argv);
    Red::setup(app);
    Red::RedTest::run(app.arguments().at(1), tmp.path());
}
