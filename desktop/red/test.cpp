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
            if (win.result.preview) {
                REQUIRE(win.result.pdf.isEmpty());
                REQUIRE(win.quickView->isVisible() && !win.reader->isVisible());
                qInfo() << "quick ms" << win.result.milliseconds << win.input;
                QTest::qWait(100);
                return;
            }
            REQUIRE(win.result.pdf.startsWith("%PDF-") || !win.result.directFile.isEmpty());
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
        REQUIRE(win.pull->geometry().right() == win.centralWidget()->width() - 27);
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
        REQUIRE(win.result.preview && !win.result.office);
        auto grid = win.quickView->grid;
        auto model = grid->model();
        REQUIRE(model->index(1, 0).data().toString() == "Январь");
        grid->selectionModel()->select(QItemSelection(model->index(1, 0), model->index(1, 1)),
                                       QItemSelectionModel::ClearAndSelect);
        QTest::mouseClick(grid->viewport(), Qt::RightButton, {}, QPoint(15, 35));
        checkText("Январь\t30");
        REQUIRE(win.grab().save("red-table.png"));
        win.quickView->find("Итого");
        REQUIRE(grid->currentIndex().row() == 3);
        REQUIRE(win.switcher->isVisible());
        QTest::keyClick(grid, Qt::Key_F6);
        wait();
        REQUIRE(win.result.office && !win.result.preview);
        REQUIRE(reader->percent() == 100 && !reader->hasSelection());
        auto cell = locate("Январь", 2, 0.4);
        QTest::mouseDClick(viewport, Qt::LeftButton, {}, cell);
        QTest::mouseRelease(viewport, Qt::LeftButton, {}, cell);
        QTest::mouseClick(viewport, Qt::RightButton, {}, cell);
        checkText("Январь");
        REQUIRE(win.grab().save("red-excel.png"));
        win.open(book, false, false, Window::Action::Print);
        wait();
        REQUIRE(win.result.cached && win.result.office);
        REQUIRE(QDir(root).entryList({"*.pdf"}, QDir::Files).isEmpty());
        REQUIRE(!QDir(root + "/.rusty-office").exists());
        auto dir = QStandardPaths::writableLocation(QStandardPaths::CacheLocation) + "/pdf";
        REQUIRE(!QDir(dir).exists());
        const auto pathPdf = root + "/Счёт.PDF";
        REQUIRE(writePrivate(pathPdf, win.result.pdf));
        win.options.destination = Destination::System;
        win.open(pathPdf);
        wait();
        REQUIRE(win.result.directFile == pathPdf && win.result.pdf.isEmpty() && !win.switcher->isVisible());
        REQUIRE(win.grab().save("red-pdf.png"));
        win.options.destination = Destination::Internal;
        win.open(input, false, false, Window::Action::Quick);
        wait();
        REQUIRE(win.result.preview && win.result.preview->text.contains("Квадратное"));
        REQUIRE(win.grab().save("red-text.png"));
        REQUIRE(!QDir(dir).exists());
        REQUIRE(options.enabled.contains("pdf") && !options.enabled.contains("csv") &&
                !options.enabled.contains("pptx"));
        const auto csv = root + "/report.csv";
        REQUIRE(writePrivate(csv, "Месяц;Сумма\r\n\"Тест;строки\";2,25\r\n"));
        REQUIRE(!convert(csv, options).error.isEmpty());
        QMimeData drop;
        drop.setUrls({QUrl::fromLocalFile(csv)});
        QDragEnterEvent disabled(QPoint(2, 2), Qt::CopyAction, &drop, Qt::LeftButton, {});
        win.dragEnterEvent(&disabled);
        REQUIRE(!disabled.isAccepted());
        QTimer::singleShot(100, [&] {
            auto dlg = qobject_cast<QDialog *>(QApplication::activeModalWidget());
            REQUIRE(dlg);
            dlg->findChild<QTabWidget *>()->setCurrentIndex(1);
            auto toggle = dlg->findChild<QCheckBox *>("allow-csv");
            REQUIRE(toggle && !toggle->isChecked());
            REQUIRE(dlg->findChild<QCheckBox *>("allow-pdf")->isChecked());
            REQUIRE(dlg->findChild<QCheckBox *>("fast-xlsx")->isChecked());
            REQUIRE(dlg->grab().save("red-formats.png"));
            toggle->click();
            dlg->findChild<QCheckBox *>("allow-djvu")->click();
            dlg->accept();
        });
        win.settings();
        REQUIRE(Options::load().enabled.contains("csv"));
        QDragEnterEvent enabled(QPoint(2, 2), Qt::CopyAction, &drop, Qt::LeftButton, {});
        win.dragEnterEvent(&enabled);
        REQUIRE(enabled.isAccepted());
        win.open(csv);
        wait();
        REQUIRE(model->index(1, 0).data().toString() == "Тест;строки");
        REQUIRE(model->index(1, 1).data().toString() == "2,25");
        QImage image(900, 1250, QImage::Format_RGB32);
        image.fill(Qt::white);
        QPainter paint(&image);
        paint.setFont(QFont("Liberation Sans", 36));
        paint.drawText(QRect(55, 30, 800, 200), Qt::AlignVCenter, "Red   ·   DjVu");
        paint.end();
        REQUIRE(image.save(root + "/scan.ppm"));
        const auto djvu = root + "/scan.djvu";
        REQUIRE(QProcess::execute("/usr/bin/c44", {root + "/scan.ppm", djvu}) == 0);
        win.open(djvu);
        wait();
        REQUIRE(win.reader->pageCount() == 1 && !win.save->isEnabled());
        REQUIRE(win.grab().save("red-djvu.png"));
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
            auto direct = convert(old, trusted);
            if (!direct.error.isEmpty())
                qFatal("%s", qPrintable(direct.error));
            REQUIRE(direct.preview && direct.pdf.isEmpty());
            if (excel)
                REQUIRE(direct.preview->sheets[0].at(1, 0) == "Январь");
            else
                REQUIRE(direct.preview->text.contains("Квадратное"));
            qInfo() << "legacy quick ms" << direct.milliseconds << old;
            trusted.quick.clear();
            auto imported = convert(old, trusted);
            if (!imported.error.isEmpty())
                qFatal("%s", qPrintable(imported.error));
            REQUIRE(imported.pdf.startsWith("%PDF-"));
        }
        Options allTypes;
        for (const auto &type : formats())
            if (!allTypes.enabled.contains(type.ext))
                allTypes.enabled << type.ext;
        auto fixture = QDir(examples).absoluteFilePath("../../desktop/red/fixtures/");
        auto generate = [&](QString src, QString ext) {
            auto tool = QStandardPaths::findExecutable("libreoffice");
            auto profile = "-env:UserInstallation=" + QUrl::fromLocalFile(root + "/profile").toString();
            REQUIRE(QProcess::execute(
                        tool, {profile, "--headless", "--convert-to", ext, "--outdir", root, src}) == 0);
            auto dest = root + "/" + QFileInfo(src).completeBaseName() + "." + ext;
            REQUIRE(QFileInfo(dest).isFile());
            return dest;
        };
        auto quickCheck = [&](const QString &file, QString expected) {
            auto got = convert(file, allTypes);
            if (!got.error.isEmpty())
                qFatal("%s: %s", qPrintable(file), qPrintable(got.error));
            REQUIRE(got.pdf.isEmpty() && got.preview);
            qInfo() << "quick text" << QFileInfo(file).suffix() << got.milliseconds
                    << got.preview->text.left(60);
            REQUIRE(got.preview->text.contains(expected));
        };
        auto textFile = root + "/Русский.TXT";
        REQUIRE(
            writePrivate(textFile, QTextCodec::codecForName("Windows-1251")->fromUnicode("Русский текст")));
        quickCheck(textFile, "Русский текст");
        for (QString ext : {"ppt", "pptx"})
            quickCheck(generate(fixture + "slides.fodp", ext), "Проверка");
        for (QString ext : {"odt", "rtf"})
            quickCheck(generate(input, ext), "Квадратное");
        for (QString ext : {"xlsx", "ods", "xls"}) {
            auto dest = generate(fixture + "table.fods", ext);
            allTypes.legacyTrusted = true;
            auto got = convert(dest, allTypes);
            if (!got.error.isEmpty())
                qFatal("%s: %s", qPrintable(dest), qPrintable(got.error));
            REQUIRE(got.preview && got.preview->sheets.size() == 2);
            REQUIRE(got.preview->sheets[1].at(0, 0) == "Апрель" && got.preview->sheets[1].at(0, 1) == "30");
            if (ext == "xlsx") {
                win.open(dest);
                wait();
                win.quickView->find("Апрель");
                REQUIRE(win.quickView->tabs->currentIndex() == 1 &&
                        grid->currentIndex().data().toString() == "Апрель");
            }
        }
        allTypes.quick.clear();
        for (auto file : {textFile, csv, root + "/slides.pptx", root + "/table.ods"}) {
            auto converted = convert(file, allTypes);
            if (!converted.error.isEmpty())
                qFatal("%s: %s", qPrintable(file), qPrintable(converted.error));
            REQUIRE(converted.pdf.startsWith("%PDF-"));
            REQUIRE(Pdf::load(converted.pdf)->sizes.size() > 0);
        }
        auto denied = allTypes;
        denied.enabled.removeAll("xlsx");
        REQUIRE(!convert(book, denied).error.isEmpty());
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
    qputenv("XDG_DATA_HOME", tmp.filePath("data").toUtf8());
    qputenv("XDG_CACHE_HOME", tmp.filePath("cache").toUtf8());
    qputenv("XDG_CONFIG_HOME", tmp.filePath("config").toUtf8());
    QApplication app(argc, argv);
    Red::setup(app);
    Red::RedTest::run(app.arguments().at(1), tmp.path());
}
