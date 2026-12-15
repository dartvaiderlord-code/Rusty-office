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
        REQUIRE(win.grab().save("red-word.png"));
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
        REQUIRE(win.reader->verticalScrollBar()->value() == 0);
        QTest::keyClick(win.reader, Qt::Key_End);
        REQUIRE(win.reader->currentPage() == 1 && win.number->value() == 2);
        QTest::keyClick(win.reader, Qt::Key_Home);
        REQUIRE(win.reader->currentPage() == 0);
        win.open(book);
        wait();
        REQUIRE(win.result.office);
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
