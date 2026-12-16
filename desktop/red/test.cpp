#include "window.h"
#include "theme.h"
#include "printing.h"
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
        REQUIRE(!ViewPrefs::valid(QKeySequence::Print) && !ViewPrefs::valid(QKeySequence("Ctrl+Shift+P")));
        REQUIRE(printPages("1, 3-5, 3", 5) == QVector<int>({0, 2, 3, 4}));
        REQUIRE(printPages("3–1", 6).isEmpty() && printPages("0", 5).isEmpty());
        REQUIRE(printPages("1, 7", 6).isEmpty() && printPages("3-", 6).isEmpty());
        REQUIRE(printPages("", 4).size() == 4);
        const auto previousGtk = qgetenv("GTK_THEME");
        qputenv("GTK_THEME", "Adwaita:dark");
        applyTheme(Theme::System);
        REQUIRE(darkMode());
        qputenv("GTK_THEME", "Adwaita");
        applyTheme(Theme::System);
        REQUIRE(!darkMode());
        if (previousGtk.isNull())
            qunsetenv("GTK_THEME");
        else
            qputenv("GTK_THEME", previousGtk);
        applyTheme(Theme::System);
        const QStringList standardTypes{"pdf", "docx", "doc", "docm", "dotx", "dotm", "xlsx", "xls"};
        REQUIRE(options.enabled == standardTypes);
        for (const auto &type : formats()) {
            if (type.enabled)
                REQUIRE(!options.fast(type));
            if (type.quickOnly())
                REQUIRE(!type.enabled && options.fast(type));
        }
        // Only migrate complete, untouched presets once, including on an upgrade from 0.4.
        {
            QSettings old;
            const auto prior = standardTypes + QStringList{"xlsm", "xltx", "xltm"};
            const auto priorQuick = QStringList{"doc", "xlsx", "xls"} + defaults(true);
            old.setValue("formats/enabled", prior);
            old.setValue("formats/quick", priorQuick);
            auto migrated = Options::load();
            REQUIRE(migrated.enabled == standardTypes && migrated.quick == defaults(true));
            migrated.enabled = prior;
            migrated.quick = priorQuick;
            migrated.save();
            REQUIRE(Options::load().enabled == prior && Options::load().quick == priorQuick);
            old.remove("formats/version");
            old.setValue("formats/enabled", prior + QStringList{"csv"});
            REQUIRE(Options::load().enabled.contains("csv") && Options::load().quick == priorQuick);
            old.remove("formats");
        }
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
        qInfo() << "Standard header and footer" << win.panels->height() << win.footer->height();
        REQUIRE(win.panels->height() < 100 && win.footer->height() < 32);
        for (auto action : win.panels->findChildren<QToolButton *>()) {
            REQUIRE(!action->toolTip().contains("Копировать"));
            REQUIRE(!action->toolTip().contains("F6"));
        }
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
        auto changeTheme = [&](Theme value, bool accept) {
            QTimer::singleShot(100, [&] {
                auto dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget());
                REQUIRE(dialog);
                auto chooser = dialog->findChild<QComboBox *>("theme");
                REQUIRE(chooser && chooser->count() == 3);
                chooser->setCurrentIndex(int(value));
                QTest::qWait(150);
                if (value == Theme::Dark)
                    REQUIRE(dialog->grab().save("red-theme.png"));
                dialog->findChild<QDialogButtonBox *>()
                    ->button(accept ? QDialogButtonBox::Save : QDialogButtonBox::Cancel)
                    ->click();
            });
            win.settings();
            QApplication::setActiveWindow(&win);
            QTest::qWait(80);
        };
        REQUIRE(preferredTheme() == Theme::System);
        changeTheme(Theme::Dark, true);
        REQUIRE(darkMode() && preferredTheme() == Theme::Dark);
        win.toast->hide();
        REQUIRE(win.grab().save("red-dark.png"));
        changeTheme(Theme::Light, false);
        REQUIRE(darkMode() && preferredTheme() == Theme::Dark);
        changeTheme(Theme::Light, true);
        REQUIRE(!darkMode());
        auto printDialog = [&](int expected, QString shot) {
            QTimer::singleShot(120, [&, expected, shot] {
                auto dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget());
                REQUIRE(dialog && dialog->objectName() == "printDialog");
                auto list = dialog->findChild<QTableWidget *>("printList");
                auto image = dialog->findChild<QLabel *>("previewPage");
                auto submit = dialog->findChild<QPushButton *>("primary");
                REQUIRE(list && image && submit);
                for (int i = 0;
                     i < 600 && (!submit->isEnabled() || image->pixmap(Qt::ReturnByValue).isNull()); ++i)
                    QTest::qWait(30);
                REQUIRE(list->rowCount() == expected);
                REQUIRE(submit->isEnabled() && !image->pixmap(Qt::ReturnByValue).isNull());
                dialog->resize(960, 660);
                QTest::qWait(100);
                REQUIRE(dialog->grab().save(shot));
                auto edit = dialog->findChild<QLineEdit *>("printRange");
                QTest::keyClicks(edit, "99999");
                REQUIRE(!submit->isEnabled());
                edit->selectAll();
                QTest::keyClicks(edit, "1");
                REQUIRE(submit->isEnabled());
                if (expected > 1) {
                    auto buttons = dialog->findChildren<QToolButton *>();
                    for (auto *b : buttons)
                        if (b->toolTip() == "Ниже") {
                            auto first = list->item(0, 0)->text();
                            b->click();
                            REQUIRE(list->item(1, 0)->text() == first && list->item(1, 1)->text() == "1");
                        }
                }
                QTest::keyClick(dialog, Qt::Key_Escape);
            });
        };
        printDialog(1, "red-print.png");
        QTest::keyClick(reader, Qt::Key_P, Qt::ControlModifier);
        QApplication::setActiveWindow(&win);
        REQUIRE(win.result.pdf.startsWith("%PDF-"));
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
        REQUIRE(win.result.office && !win.result.preview && win.ocrButton->isEnabled());
        QTest::keyClick(reader, Qt::Key_F6);
        wait();
        REQUIRE(win.result.preview && !win.result.office && !win.ocrButton->isEnabled());
        auto grid = win.quickView->grid;
        auto model = grid->model();
        REQUIRE(model->index(1, 0).data().toString() == "Январь");
        grid->selectionModel()->select(QItemSelection(model->index(1, 0), model->index(1, 1)),
                                       QItemSelectionModel::ClearAndSelect);
        QTest::mouseClick(grid->viewport(), Qt::RightButton, {}, QPoint(15, 35));
        checkText("Январь\t30");
        REQUIRE(win.grab().save("red-table.png"));
        applyTheme(Theme::Dark);
        REQUIRE(win.grab().save("red-table-dark.png"));
        applyTheme(Theme::Light);
        win.quickView->find("Итого");
        REQUIRE(grid->currentIndex().row() == 3);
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
        REQUIRE(win.result.directFile == pathPdf && win.result.pdf.isEmpty());
        REQUIRE(win.grab().save("red-pdf.png"));
        applyTheme(Theme::Dark);
        printDialog(2, "red-batch.png");
        win.printFiles({input, pathPdf});
        QApplication::setActiveWindow(&win);
        applyTheme(Theme::Light);
        auto firstPrint = preparePrint("pages.docx", options);
        auto secondPrint = preparePrint(pathPdf, options);
        REQUIRE(firstPrint.count == 2 && secondPrint.count > 0);
        firstPrint.range = "2";
        secondPrint.range = "1";
        PrintOptions printSettings;
        printSettings.output = root + "/Сборник.pdf";
        auto batch = printQueue({firstPrint, secondPrint}, printSettings, std::make_shared<PrintProgress>());
        REQUIRE(batch.error.isEmpty() && batch.pages == 2);
        auto combined = Pdf::load({}, printSettings.output);
        REQUIRE(combined->sizes.size() == 2);
        REQUIRE(combined->layer(0).text.contains("Проверка поставки"));
        REQUIRE(combined->layer(1).text.contains("Январь"));
        REQUIRE(writePrivate("red-test-output.pdf", QByteArray("keep")));
        printSettings.output = "red-test-output.pdf";
        auto badPrint = firstPrint;
        badPrint.range = "0";
        REQUIRE(!printQueue({firstPrint, badPrint}, printSettings, std::make_shared<PrintProgress>())
                     .error.isEmpty());
        auto stopped = std::make_shared<PrintProgress>();
        stopped->stop();
        REQUIRE(!printQueue({firstPrint}, printSettings, stopped).error.isEmpty());
        REQUIRE(QFileInfo(printSettings.output).size() == 4);
        printSettings.output = pathPdf;
        REQUIRE(!printQueue({secondPrint}, printSettings, std::make_shared<PrintProgress>()).error.isEmpty());
        printSettings.output = "red-test-output.pdf";
        printSettings.mono = true;
        printSettings.paper = "A5";
        printSettings.orientation = 2;
        REQUIRE(printQueue({secondPrint}, printSettings, std::make_shared<PrintProgress>()).error.isEmpty());
        auto raster = Pdf::load({}, printSettings.output);
        REQUIRE(raster->sizes[0].width() > raster->sizes[0].height());
        REQUIRE(!raster->render(0, 540).isNull());
        auto gridPath = root + "/grid.xltx";
        REQUIRE(QFile::copy(book, gridPath));
        auto gridOptions = options;
        REQUIRE(!preparePrint(gridPath, gridOptions).error.isEmpty());
        gridOptions.enabled << "xltx";
        const auto gridPrint = preparePrint(gridPath, gridOptions);
        REQUIRE(gridPrint.count > 0 && Pdf::load({}, gridPrint.rendered)->layer(0).text.contains("Январь"));
        qInfo() << "Print queue OK";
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
            dlg->findChild<QCheckBox *>("fast-xlsx")->click();
            dlg->findChild<QCheckBox *>("allow-xlsm")->click();
            dlg->findChild<QCheckBox *>("allow-doc")->click();
            dlg->findChild<QPushButton *>("resetFormats")->click();
            for (const auto &type : formats()) {
                auto allow = dlg->findChild<QCheckBox *>("allow-" + type.ext);
                REQUIRE(allow && allow->isChecked() == standardTypes.contains(type.ext));
                if (auto fast = dlg->findChild<QCheckBox *>("fast-" + type.ext))
                    REQUIRE(fast->isChecked() == type.quick);
            }
            dlg->resize(685, 670);
            QTest::qWait(50);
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
        paint.drawText(QRect(55, 260, 800, 140), Qt::AlignVCenter, "Проверка 2026");
        paint.end();
        REQUIRE(image.save(root + "/scan.ppm"));
        const auto djvu = root + "/scan.djvu";
        REQUIRE(QProcess::execute("/usr/bin/c44", {root + "/scan.ppm", djvu}) == 0);
        win.open(djvu);
        wait();
        REQUIRE(win.reader->pageCount() == 1 && !win.save->isEnabled());
        REQUIRE(win.grab().save("red-djvu.png"));
        auto scannedPrint = preparePrint(djvu, win.options);
        REQUIRE(scannedPrint.count == 1);
        printSettings.output = "red-test-djvu.pdf";
        REQUIRE(printQueue({scannedPrint}, printSettings, std::make_shared<PrintProgress>()).error.isEmpty());
        REQUIRE(!win.options.skipWarnings && !reader->ocr.enabled);
        auto settingsForOcr = [&](bool enabled) {
            QTimer::singleShot(100, [&] {
                auto dlg = qobject_cast<QDialog *>(QApplication::activeModalWidget());
                REQUIRE(dlg);
                dlg->findChild<QTabWidget *>()->setCurrentIndex(3);
                auto ocr = dlg->findChild<QCheckBox *>("ocrOnSelection");
                auto skip = dlg->findChild<QCheckBox *>("skipOpenWarnings");
                REQUIRE(ocr && skip && ocr->isChecked() != enabled && skip->isChecked() != enabled);
                ocr->click();
                skip->click();
                if (enabled)
                    REQUIRE(dlg->grab().save("red-compatibility.png"));
                dlg->findChild<QDialogButtonBox *>()->button(QDialogButtonBox::Save)->click();
            });
            win.settings();
            QApplication::setActiveWindow(&win);
            REQUIRE(reader->ocr.enabled == enabled && ViewPrefs::load().ocr == enabled);
            REQUIRE(win.options.skipWarnings == enabled && Options::load().skipWarnings == enabled);
        };
        auto at = [&](double x, double y) {
            const auto page = reader->boxes[0];
            return page.topLeft() + QPoint(qRound(x * page.width()), qRound(y * page.height())) -
                   QPoint(reader->horizontalScrollBar()->value(), reader->verticalScrollBar()->value());
        };
        auto awaitOcr = [&](const QString &expected) {
            for (int i = 0; i < 650 && reader->ocr.process; ++i)
                QTest::qWait(25);
            REQUIRE(!reader->ocr.process);
            const auto recognized = reader->ocr.preview->toPlainText();
            qInfo() << "OCR" << recognized;
            if (recognized != expected)
                qFatal("OCR error: %s", qPrintable(win.toast->text()));
            REQUIRE(reader->ocr.panel->isVisible());
        };
        const auto scanLeft = at(0.03, 0.21), right = at(0.8, 0.30);
        REQUIRE(reader->ocrPageAt(scanLeft) == -1);
        REQUIRE(win.ocrButton->isEnabled() && !win.ocrButton->isChecked());
        auto bar = win.tools->layout();
        auto previous = bar->itemAt(bar->indexOf(win.ocrButton) - 1)->widget();
        REQUIRE(previous && previous->toolTip().contains("Поиск"));
        QTest::mouseClick(win.ocrButton, Qt::LeftButton);
        REQUIRE(reader->ocr.enabled && win.ocrButton->isChecked() && ViewPrefs::load().ocr);
        QTest::mouseClick(win.ocrButton, Qt::LeftButton);
        REQUIRE(!reader->ocr.enabled && !ViewPrefs::load().ocr);
        settingsForOcr(true);
        REQUIRE(win.ocrButton->isChecked());
        clipboard->setText("sentinel");
        drag(scanLeft, right);
        awaitOcr("Проверка 2026");
        REQUIRE(clipboard->text() == "sentinel");
        QTest::mouseClick(viewport, Qt::RightButton, {}, right);
        checkText("Проверка 2026");
        QTest::keyClick(reader, Qt::Key_Escape);
        REQUIRE(!reader->hasSelection() && !reader->ocr.panel->isVisible());

        const QString scanned = root + "/Скан.pdf";
        {
            QPdfWriter writer(scanned);
            writer.setResolution(72);
            writer.setPageSize(QPageSize(QPageSize::A4));
            writer.setPageMargins(QMarginsF(0, 0, 0, 0));
            QPainter pdfPainter(&writer);
            pdfPainter.setFont(QFont("Liberation Sans", 18, QFont::Bold));
            pdfPainter.drawText(50, 66, "Архив документов");
            QImage scan(1400, 620, QImage::Format_RGB32);
            scan.fill(Qt::white);
            QPainter ink(&scan);
            QFont font("Liberation Sans");
            font.setPixelSize(60);
            ink.setFont(font);
            ink.drawText(65, 110, "Проверка 2026");
            ink.drawText(65, 240, "Document reader");
            ink.drawText(65, 602, "Номер записи 184");
            ink.end();
            pdfPainter.drawImage(QRect(50, 96, 490, 217), scan);
        }
        QFile sample(scanned);
        REQUIRE(sample.open(QIODevice::ReadOnly));
        REQUIRE(writePrivate("test-ocr.pdf", sample.readAll()));
        win.open(scanned);
        wait();
        REQUIRE(reader->layers.object(0) && !reader->layers.object(0)->text.contains("2026"));
        drag(locate("Архив", 0, 0.1), locate("Архив", 4, 0.9));
        REQUIRE(!reader->hasOcrArea());
        QTest::keyClick(reader, Qt::Key_C, Qt::ControlModifier);
        checkText("Архив");
        const auto topLeft = at(0.094, 0.122), bottomRight = at(0.63, 0.241);
        drag(bottomRight, topLeft);
        awaitOcr("Проверка 2026\nDocument reader");
        REQUIRE(clipboard->text() == "Архив");
        REQUIRE(!win.toast->isVisible());
        REQUIRE(win.grab().save("red-ocr.png"));
        QTest::keyClick(reader, Qt::Key_C, Qt::ControlModifier);
        checkText("Проверка 2026\nDocument reader");
        reader->setZoom(125);
        REQUIRE(reader->ocr.panel->isVisible());
        drag(at(0.095, 0.207), at(0.62, 0.207));
        QTest::mouseClick(viewport, Qt::RightButton, {}, at(0.45, 0.207));
        awaitOcr("Document reader");
        checkText("Document reader");
        drag(at(0.095, 0.41), at(0.53, 0.48));
        for (int i = 0; i < 650 && reader->ocr.process; ++i)
            QTest::qWait(25);
        REQUIRE(!reader->hasOcrArea() && clipboard->text() == "Document reader");
        drag(at(0.094, 0.122), at(0.63, 0.241));
        reader->copy();
        win.open(djvu);
        wait();
        REQUIRE(!reader->hasOcrArea() && clipboard->text() == "Document reader");
        settingsForOcr(false);
        REQUIRE(!win.ocrButton->isChecked());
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
            if (!excel) {
                auto answer = [&](bool accept) {
                    QTimer::singleShot(60, [accept] {
                        auto dialog = qobject_cast<QMessageBox *>(QApplication::activeModalWidget());
                        REQUIRE(dialog && dialog->text().contains("установленный на этом компьютере"));
                        REQUIRE(dialog->text().contains("локально"));
                        auto skip = dialog->checkBox();
                        REQUIRE(skip && !skip->isChecked() && skip->text() == "Больше не спрашивать");
                        REQUIRE(dialog->grab().save("red-warning.png"));
                        skip->click();
                        dialog->button(accept ? QMessageBox::Open : QMessageBox::Cancel)->click();
                    });
                };
                const auto before = win.input;
                answer(false);
                win.open(old);
                REQUIRE(win.input == before && !Options::load().skipOfficeWarning);
                answer(true);
                win.open(old);
                wait();
                REQUIRE(win.result.pdf.startsWith("%PDF-"));
                REQUIRE(Options::load().skipOfficeWarning && !Options::load().skipWarnings);
                win.open(old);
                wait();
                REQUIRE(win.result.cached);
                // The LibreOffice checkbox must not suppress a quick legacy-import prompt.
                QTimer::singleShot(60, [] {
                    auto dialog = qobject_cast<QMessageBox *>(QApplication::activeModalWidget());
                    REQUIRE(dialog && !dialog->checkBox() && !dialog->text().contains("LibreOffice"));
                    dialog->button(QMessageBox::Cancel)->click();
                });
                win.open(old, false, false, Window::Action::Quick);
                REQUIRE(!win.result.preview);
                QTimer::singleShot(60, [] {
                    auto dlg = qobject_cast<QDialog *>(QApplication::activeModalWidget());
                    REQUIRE(dlg);
                    dlg->findChild<QTabWidget *>()->setCurrentIndex(3);
                    auto skip = dlg->findChild<QCheckBox *>("skipOfficeWarning");
                    REQUIRE(skip && skip->isChecked() && skip->isEnabled());
                    skip->click();
                    dlg->findChild<QDialogButtonBox *>()->button(QDialogButtonBox::Save)->click();
                });
                win.settings();
                REQUIRE(!win.options.skipOfficeWarning && !Options::load().skipOfficeWarning);
                win.options.skipWarnings = true;
                win.open(old, false, false, Window::Action::Quick);
                wait();
                REQUIRE(win.result.preview && win.result.preview->text.contains("Квадратное"));
                win.options.skipWarnings = false;
            }
            Options trusted;
            trusted.legacyTrusted = true;
            trusted.quick << (excel ? "xls" : "doc");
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
        allTypes.quick << "xlsx" << "xls";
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
                win.open(dest, false, false, Window::Action::Quick);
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
        // Older consent for DOC/XLS must not suppress the PPTX print warning.
        win.options = allTypes;
        REQUIRE(win.options.legacyTrusted && !win.options.skipWarnings);
        const auto oldInput = win.input;
        QTimer::singleShot(60, [&] {
            auto dialog = qobject_cast<QMessageBox *>(QApplication::activeModalWidget());
            REQUIRE(dialog && dialog->text().contains("LibreOffice"));
            dialog->button(QMessageBox::Cancel)->click();
        });
        win.open(root + "/slides.pptx");
        REQUIRE(win.input == oldInput);
        win.options.skipWarnings = true;
        win.open(root + "/slides.pptx");
        wait();
        REQUIRE(win.result.pdf.startsWith("%PDF-"));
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
