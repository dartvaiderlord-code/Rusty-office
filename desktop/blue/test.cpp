#include "../common/template_test.h"
#include "../common/ribbon_test.h"
#include <QTest>
#include <zip.h>
#include <cstring>
#define REQUIRE(expr)                                                                                        \
    do {                                                                                                     \
        if (!(expr))                                                                                         \
            qFatal("Failed: %s (%d)", #expr, __LINE__);                                                      \
    } while (false)

class BlueTest {
    static QByteArray pictureSample(const QString &path) {
        QImage tile(4, 3, QImage::Format_RGB32);
        tile.fill(QColor("#186fac"));
        QByteArray png;
        QBuffer output(&png);
        REQUIRE(output.open(QIODevice::WriteOnly));
        REQUIRE(tile.save(&output, "PNG"));
        output.close();
        // Minimal OPC package independent of the Word writer. The first
        // picture is inline between two text runs. The second is linked.
        QByteArray xml = R"xml(<w:document
 xmlns:w="http://schemas.openxmlformats.org/wordprocessingml/2006/main"
 xmlns:wp="http://schemas.openxmlformats.org/drawingml/2006/wordprocessingDrawing"
 xmlns:a="http://schemas.openxmlformats.org/drawingml/2006/main"
 xmlns:pic="http://schemas.openxmlformats.org/drawingml/2006/picture"
 xmlns:r="http://schemas.openxmlformats.org/officeDocument/2006/relationships">
 <w:body><w:p><w:r><w:t>Start</w:t></w:r>
 <w:r><w:drawing><wp:inline><wp:extent cx="914400" cy="685800"/>
 <wp:docPr id="1" name="Sample"/>
 <a:graphic><a:graphicData uri="http://schemas.openxmlformats.org/drawingml/2006/picture">
 <pic:pic><pic:nvPicPr><pic:cNvPr id="1" name="tile.png"/><pic:cNvPicPr/></pic:nvPicPr>
 <pic:blipFill><a:blip r:embed="rId1"/><a:stretch><a:fillRect/></a:stretch></pic:blipFill>
 <pic:spPr><a:xfrm><a:off x="0" y="0"/><a:ext cx="914400" cy="685800"/></a:xfrm>
 <a:prstGeom prst="rect"><a:avLst/></a:prstGeom></pic:spPr></pic:pic>
 </a:graphicData></a:graphic></wp:inline></w:drawing></w:r>
 <w:r><w:t>End</w:t></w:r></w:p>
 <w:p><w:pPr><w:pStyle w:val="Statement"/></w:pPr><w:r><w:t>Report</w:t></w:r></w:p><w:sectPr/></w:body></w:document>)xml";
        int start = xml.indexOf("<w:r><w:drawing>");
        int end = xml.indexOf("</w:drawing></w:r>") + int(strlen("</w:drawing></w:r>"));
        auto linked = xml.mid(start, end - start);
        linked.replace("r:embed=\"rId1\"", "r:link=\"rId2\"").replace("id=\"1\"", "id=\"2\"");
        xml.insert(end, linked);
        QMap<QByteArray, QByteArray> parts{
            {"[Content_Types].xml", R"xml(<Types xmlns="http://schemas.openxmlformats.org/package/2006/content-types">
              <Default Extension="rels" ContentType="application/vnd.openxmlformats-package.relationships+xml"/>
              <Default Extension="xml" ContentType="application/xml"/>
              <Default Extension="png" ContentType="image/png"/>
              <Override PartName="/word/document.xml" ContentType="application/vnd.openxmlformats-officedocument.wordprocessingml.document.main+xml"/>
              <Override PartName="/word/styles.xml" ContentType="application/vnd.openxmlformats-officedocument.wordprocessingml.styles+xml"/>
              </Types>)xml"},
            {"_rels/.rels", R"xml(<Relationships xmlns="http://schemas.openxmlformats.org/package/2006/relationships">
              <Relationship Id="rId1" Type="http://schemas.openxmlformats.org/officeDocument/2006/relationships/officeDocument" Target="word/document.xml"/>
              </Relationships>)xml"},
            {"word/_rels/document.xml.rels", R"xml(<Relationships xmlns="http://schemas.openxmlformats.org/package/2006/relationships">
              <Relationship Id="rId1" Type="http://schemas.openxmlformats.org/officeDocument/2006/relationships/image" Target="media/tile.png"/>
              <Relationship Id="rId3" Type="http://schemas.openxmlformats.org/officeDocument/2006/relationships/styles" Target="styles.xml"/>
              <Relationship Id="rId2" Type="http://schemas.openxmlformats.org/officeDocument/2006/relationships/image" TargetMode="External" Target="https://example.invalid/tile.png"/>
              </Relationships>)xml"},
            {"word/styles.xml", R"xml(<w:styles xmlns:w="http://schemas.openxmlformats.org/wordprocessingml/2006/main">
              <w:style w:type="paragraph" w:styleId="Base"><w:name w:val="Base"/>
                <w:rPr><w:b/><w:color w:val="228844"/></w:rPr>
              </w:style>
              <w:style w:type="paragraph" w:styleId="Statement"><w:name w:val="Statement"/>
                <w:basedOn w:val="Base"/><w:pPr><w:jc w:val="center"/></w:pPr><w:rPr><w:sz w:val="30"/></w:rPr>
              </w:style></w:styles>)xml"},
            {"word/document.xml", xml}, {"word/media/tile.png", png}};
        auto zip = zip_open(QFile::encodeName(path).constData(), ZIP_CREATE | ZIP_EXCL, nullptr);
        REQUIRE(zip);
        for (auto it = parts.cbegin(); it != parts.cend(); ++it) {
            auto source = zip_source_buffer(zip, it.value().constData(), it.value().size(), 0);
            REQUIRE(source && zip_file_add(zip, it.key().constData(), source, 0) >= 0);
        }
        REQUIRE(zip_close(zip) == 0);
        return png;
    }

    static void checkEditing(Blue &win, const QTemporaryDir &tmp) {
        // Expanding Unicode case mappings keep both the selection and runs.
        QTextDocument sample;
        QTextCursor mixed(&sample);
        QTextCharFormat strong;
        strong.setFontWeight(QFont::Bold);
        strong.setFontPointSize(16);
        mixed.insertText("пи", strong);
        mixed.insertText("СьМО ß", QTextCharFormat());
        mixed.insertBlock();
        mixed.insertText("🎯 ёж");
        mixed.select(QTextCursor::Document);
        mixed = editing::changeCase(mixed, editing::LetterCase::Title);
        REQUIRE(sample.toPlainText() == "Письмо ß\n🎯 Ёж");
        mixed = editing::changeCase(mixed, editing::LetterCase::Upper);
        REQUIRE(mixed.selectionEnd() == sample.characterCount() - 1);
        REQUIRE(sample.toPlainText() == "ПИСЬМО SS\n🎯 ЁЖ");
        REQUIRE(sample.find("ПИ").charFormat().font().bold());
        REQUIRE(!sample.find("СЬМО").charFormat().font().bold());
        sample.undo();
        REQUIRE(sample.toPlainText() == "Письмо ß\n🎯 Ёж");

        // A whole paragraph includes its layout but never its annotations.
        auto first = sample.find("Письмо ß");
        QTextBlockFormat alignment;
        alignment.setAlignment(Qt::AlignRight);
        first.mergeBlockFormat(alignment);
        QTextCharFormat note;
        note.setProperty(paragraph::Comment, "source");
        first.mergeCharFormat(note);
        auto copied = editing::sample(first);
        REQUIRE(copied && copied->paragraph);
        auto last = sample.find("Ёж");
        QTextCharFormat link;
        link.setAnchor(true);
        link.setAnchorHref("https://example.org");
        link.setProperty(paragraph::LinkId, "rId1");
        last.mergeCharFormat(link);
        editing::applySample(last, *copied);
        REQUIRE(last.blockFormat().alignment() & Qt::AlignRight);
        REQUIRE(last.charFormat().anchorHref() == "https://example.org");
        REQUIRE(last.charFormat().stringProperty(paragraph::LinkId) == "rId1");
        REQUIRE(last.charFormat().font().bold() && !last.charFormat().hasProperty(paragraph::Comment));
        sample.undo();
        REQUIRE(!last.charFormat().font().bold() && !(last.blockFormat().alignment() & Qt::AlignRight));

        REQUIRE(win.openFile({}));
        auto doc = win.edit->document();
        QTextCursor cursor(doc);
        cursor.insertText("Alpha", strong);
        QTextCharFormat regular;
        regular.setFontPointSize(12);
        cursor.insertText(" beta Gamma", regular);
        cursor.insertBlock();
        cursor.insertText("alpha alphabet", regular);
        auto select = [&](QString value) {
            auto text = doc->find(value, 0, QTextDocument::FindCaseSensitively);
            REQUIRE(!text.isNull());
            win.edit->setTextCursor(text);
        };
        auto clickWord = [&](QString value) {
            auto text = doc->find(value);
            text.setPosition(text.selectionStart() + 1);
            auto point = win.edit->cursorRect(text).center();
            QTest::mouseClick(win.edit->viewport(), Qt::LeftButton, Qt::NoModifier, point);
        };
        select("Alpha beta");
        win.insertSymbol("«»", true);
        REQUIRE(win.edit->textCursor().selectedText() == "Alpha beta");
        REQUIRE(doc->toPlainText().startsWith("«Alpha beta»"));
        REQUIRE(doc->find("Alpha").charFormat().font().bold());
        REQUIRE(!doc->find("beta").charFormat().font().bold());
        win.history(false);
        REQUIRE(doc->toPlainText().startsWith("Alpha beta"));
        win.edit->moveCursor(QTextCursor::End);
        QTest::keyClick(win.paper, Qt::Key_Space, Qt::ControlModifier | Qt::ShiftModifier);
        REQUIRE(doc->characterAt(doc->characterCount() - 2) == QChar(0x00a0));
        QTest::keyClick(win.paper, Qt::Key_Minus, Qt::ControlModifier | Qt::ShiftModifier);
        REQUIRE(doc->characterAt(doc->characterCount() - 2) == QChar(0x2011));
        win.history(false);
        REQUIRE(doc->characterAt(doc->characterCount() - 2) == QChar(0x00a0));
        win.history(false);
        REQUIRE(doc->toPlainText().endsWith("alphabet"));
        select("Alpha");
        QTest::mouseClick(win.paintButton, Qt::LeftButton);
        REQUIRE(win.edit->painting && !win.pinned);
        clickWord("beta");
        REQUIRE(!win.edit->painting && doc->find("beta").charFormat().font().bold());
        win.history(false);
        REQUIRE(!doc->find("beta").charFormat().font().bold());
        select("Alpha");
        QTest::mouseDClick(win.paintButton, Qt::LeftButton);
        clickWord("beta");
        clickWord("Gamma");
        REQUIRE(win.pinned && win.edit->painting);
        REQUIRE(doc->find("beta").charFormat().font().bold());
        REQUIRE(doc->find("Gamma").charFormat().font().bold());
        QTest::keyClick(win.paper, Qt::Key_Escape);
        REQUIRE(!win.pinned && !win.edit->painting);
        win.history(false);
        REQUIRE(!doc->find("Gamma").charFormat().font().bold());
        select("Alpha");
        QTest::keyClick(win.paper, Qt::Key_C, Qt::ControlModifier | Qt::ShiftModifier);
        select("Gamma");
        QTest::keyClick(win.paper, Qt::Key_V, Qt::ControlModifier | Qt::AltModifier);
        REQUIRE(doc->find("Gamma").charFormat().font().bold());
        select("beta");
        QTest::keyClick(win.paper, Qt::Key_F3, Qt::ShiftModifier);
        REQUIRE(win.edit->textCursor().selectedText() == "Beta");
        win.edit->selectAll();
        QTest::keyClick(win.paper, Qt::Key_BracketRight, Qt::ControlModifier);
        REQUIRE(doc->find("Gamma").charFormat().fontPointSize() == 17);
        REQUIRE(doc->find("alphabet").charFormat().fontPointSize() == 13);
        win.history(false);
        REQUIRE(doc->find("Gamma").charFormat().fontPointSize() == 16);
        REQUIRE(doc->find("alphabet").charFormat().fontPointSize() == 12);
        win.edit->selectAll();
        QTest::keyClick(win.paper, Qt::Key_M, Qt::ControlModifier);
        REQUIRE(doc->firstBlock().blockFormat().leftMargin() == 48);
        REQUIRE(doc->lastBlock().blockFormat().leftMargin() == 48);
        auto file = tmp.filePath("Оформление.docx");
        REQUIRE(win.saveFile(file) && win.openFile(file));
        doc = win.edit->document();
        REQUIRE(doc->find("Gamma").charFormat().font().bold());
        REQUIRE(doc->toPlainText() == "Alpha Beta Gamma\nalpha alphabet");
        REQUIRE(qAbs(doc->lastBlock().blockFormat().leftMargin() - 48.) < 1);

        select("Alpha");
        QTest::keyClick(win.paper, Qt::Key_F, Qt::ControlModifier);
        REQUIRE(win.findBar->isVisible() && !win.replaceRow->isVisible());
        REQUIRE(win.needle->text() == "Alpha");
        REQUIRE(QTest::qWaitFor([&win] { return win.detail->text().contains("1 из 5") &&
                                                !win.searchTimer.isActive(); }, 1500));
        REQUIRE(win.matchCount->text() == "1 из 3");
        REQUIRE(win.edit->extraSelections().size() == 3);
        win.wholeWords->setChecked(true);
        REQUIRE(QTest::qWaitFor([&win] { return !win.searchTimer.isActive(); }, 1500));
        REQUIRE(win.matchCount->text() == "1 из 2");
        QTest::keyClick(win.needle, Qt::Key_Return);
        REQUIRE(win.matchCount->text() == "2 из 2");
        QTest::keyClick(win.needle, Qt::Key_F3, Qt::ShiftModifier);
        REQUIRE(win.matchCount->text() == "1 из 2");
        win.matchCase->setChecked(true);
        REQUIRE(QTest::qWaitFor([&win] { return !win.searchTimer.isActive(); }, 1500));
        REQUIRE(win.matchCount->text() == "1 из 1");
        QTest::keyClick(win.needle, Qt::Key_H, Qt::ControlModifier);
        REQUIRE(win.replaceRow->isVisible());
        QTest::keyClick(win.replacement, Qt::Key_Escape);
        REQUIRE(!win.findBar->isVisible() && win.edit->extraSelections().isEmpty());
        REQUIRE(!win.modified);
        win.wholeWords->setChecked(false);
        win.matchCase->setChecked(false);
        REQUIRE(win.openFile({}));
    }

    static void trigger(QMenu *menu, const QString &label) {
        for (auto action : menu->actions()) {
            if (action->text() == label) {
                REQUIRE(action->isEnabled());
                action->trigger();
                return;
            }
        }
        qFatal("Missing action: %s", qPrintable(label));
    }

    static void checkPictures(Blue &win, const QTemporaryDir &tmp) {
        REQUIRE(win.openFile({}));
        auto doc = win.edit->document();
        auto clipboard = QApplication::clipboard();
        QImage tile(180, 120, QImage::Format_ARGB32_Premultiplied);
        tile.fill(QColor("#186fac"));
        QPainter painter(&tile);
        painter.fillRect(0, 0, 90, 60, QColor("#e6bc34"));
        painter.fillRect(85, 50, 50, 50, QColor("#339a79"));
        painter.end();
        clipboard->setImage(tile);
        win.edit->insertPlainText("📘 Фото ");
        QTest::keyClick(win.paper, Qt::Key_V, Qt::ControlModifier);
        REQUIRE(win.edit->toPlainText().count(QChar::ObjectReplacementCharacter) == 1);
        auto selectImage = [&] {
            auto pos = win.edit->toPlainText().indexOf(QChar::ObjectReplacementCharacter);
            REQUIRE(pos >= 0);
            QTextCursor cursor(win.edit->document());
            cursor.setPosition(pos);
            auto at = TextEditor::pictureAt(cursor);
            REQUIRE(!at.isNull());
            win.edit->setTextCursor(at);
            return at;
        };
        auto value = [&] { return pictures::fromSelection(selectImage()); };
        REQUIRE(value().pixels == tile);
        REQUIRE(value().extent == tile.size());
        QTest::qWait(290);
        REQUIRE(win.grab().save("blue-context.png"));
        auto viewport = win.edit->viewport();
        auto frame = win.edit->pictureRect(win.edit->textCursor());
        REQUIRE(frame.size() == tile.size());
        win.edit->moveCursor(QTextCursor::Start);
        QTest::mouseClick(viewport, Qt::LeftButton, Qt::NoModifier, frame.center());
        REQUIRE(win.edit->textCursor().hasSelection() && win.edit->textCursor().charFormat().isImageFormat());
        auto drag = [&](QPoint delta, bool cancel) {
            auto start = win.edit->pictureRect(win.edit->textCursor()).bottomRight();
            QTest::mousePress(viewport, Qt::LeftButton, Qt::NoModifier, start);
            QMouseEvent move(QEvent::MouseMove, start + delta, Qt::NoButton, Qt::LeftButton, Qt::NoModifier);
            QApplication::sendEvent(viewport, &move);
            REQUIRE(pictures::fromSelection(win.edit->textCursor()).extent == tile.size());
            if (cancel)
                QTest::keyClick(win.paper, Qt::Key_Escape);
            QTest::mouseRelease(viewport, Qt::LeftButton, Qt::NoModifier, start + delta);
        };
        drag({60, 40}, true);
        REQUIRE(value().extent == tile.size());
        drag({90, 60}, false);
        REQUIRE(value().extent == QSize(270, 180));
        REQUIRE(value().pixels == tile);
        auto exported = tmp.filePath("Выбранный рисунок.png");
        win.exportPicture(selectImage(), exported);
        REQUIRE(QImage(exported).convertToFormat(tile.format()) == tile);
        win.history(false);
        REQUIRE(value().extent == tile.size());
        // Real mouse input arrives through the zoomed graphics proxy.
        win.statusBar()->clearMessage();
        win.setZoom(150);
        QTest::qWait(50);
        auto surface = win.paper->viewport();
        auto corner = viewport->mapTo(win.edit, frame.bottomRight());
        auto start = win.paper->mapFromScene(corner);
        auto end = win.paper->mapFromScene(corner + QPoint(60, 40));
        QTest::mousePress(surface, Qt::LeftButton, Qt::NoModifier, start);
        QMouseEvent move(QEvent::MouseMove, end, surface->mapToGlobal(end),
                         Qt::NoButton, Qt::LeftButton, Qt::NoModifier);
        QApplication::sendEvent(surface, &move);
        REQUIRE(win.grab().save("blue-drag.png"));
        QTest::mouseRelease(surface, Qt::LeftButton, Qt::NoModifier, end);
        REQUIRE(value().extent == QSize(240, 160));
        win.history(false);
        REQUIRE(value().extent == tile.size());
        win.setZoom(100);
        QTest::keyClick(win.paper, Qt::Key_C, Qt::ControlModifier);
        REQUIRE(clipboard->mimeData()->hasImage());
        REQUIRE(clipboard->image().size() == tile.size());
        QTimer::singleShot(40, &win, [] {
            auto dlg = qobject_cast<QDialog *>(QApplication::activeModalWidget());
            REQUIRE(dlg && dlg->findChild<QPushButton *>("rotateRight"));
            dlg->findChild<QPushButton *>("rotateRight")->click();
            dlg->findChild<QSpinBox *>("cropLeft")->setValue(20);
            dlg->findChild<QCheckBox *>("pictureLock")->setChecked(false);
            dlg->findChild<QSpinBox *>("pictureWidth")->setValue(110);
            dlg->findChild<QSpinBox *>("pictureHeight")->setValue(160);
            REQUIRE(dlg->grab().save("blue-picture.png"));
            dlg->accept();
        });
        win.edit->resizePicture(selectImage());
        REQUIRE(value().pixels.size() == QSize(100, 180));
        REQUIRE(value().extent == QSize(110, 160));
        REQUIRE(value().pixels.pixelColor(99, 0) == QColor("#e6bc34"));
        win.history(false);
        REQUIRE(value().pixels == tile);
        win.history(true);
        REQUIRE(value().pixels.size() == QSize(100, 180));
        auto command = [&](QString title) {
            QMenu menu;
            win.pictureMenu(&menu, selectImage());
            trigger(&menu, title);
        };
        command("Копировать рисунок");
        win.edit->moveCursor(QTextCursor::End);
        win.edit->paste();
        REQUIRE(win.edit->toPlainText().count(QChar::ObjectReplacementCharacter) == 2);
        REQUIRE(pictures::fromSelection(TextEditor::pictureAt(win.edit->textCursor())).extent == QSize(110, 160));
        command("Удалить рисунок");
        REQUIRE(win.edit->toPlainText().count(QChar::ObjectReplacementCharacter) == 1);
        clipboard->setImage(tile);
        command("Заменить рисунок из буфера");
        REQUIRE(value().pixels == tile);
        win.history(false);
        REQUIRE(value().pixels.size() == QSize(100, 180));
        QByteArray png;
        QBuffer buffer(&png);
        REQUIRE(buffer.open(QIODevice::WriteOnly) && tile.save(&buffer, "PNG"));
        auto data = new QMimeData;
        data->setData("image/png", png);
        data->setHtml("<img src='https://example.invalid/photo.png'>");
        data->setText("https://example.invalid/photo.png");
        clipboard->setMimeData(data);
        REQUIRE(win.edit->canPaste());
        win.edit->paste();
        REQUIRE(value().pixels.size() == tile.size());
        win.history(false);
        REQUIRE(value().pixels.size() == QSize(100, 180));
        auto where = win.edit->cursorRect().center();
        std::unique_ptr<QMenu> context(win.edit->buildMenu(where));
        trigger(context.get(), "Вставить как рисунок");
        REQUIRE(value().pixels.size() == tile.size());
        win.history(false);
        REQUIRE(value().pixels.size() == QSize(100, 180));
        auto saved = tmp.filePath("Обрезка.docx");
        REQUIRE(win.saveFile(saved) && win.openFile(saved));
        REQUIRE(value().pixels.size() == QSize(100, 180));
        REQUIRE(value().extent == QSize(110, 160));
        QTimer::singleShot(40, &win, [] {
            auto dlg = qobject_cast<QDialog *>(QApplication::activeModalWidget());
            REQUIRE(dlg && dlg->findChild<QSpinBox *>("pictureWidth"));
            dlg->findChild<QSpinBox *>("pictureWidth")->setValue(55);
            REQUIRE(dlg->findChild<QSpinBox *>("pictureHeight")->value() == 80);
            dlg->accept();
        });
        win.edit->resizePicture(selectImage());
        auto changes = win.source->changes(WordSnapshot(doc));
        REQUIRE(changes && changes->size() == 1);
        REQUIRE(changes->first().toObject()["op"] == "patch_picture_size");
        REQUIRE(changes->first().toObject()["offset"] == 7);
        auto resized = tmp.filePath("Масштаб.docx");
        REQUIRE(win.saveFile(resized) && win.source && win.openFile(resized));
        REQUIRE(value().pixels.size() == QSize(100, 180));
        REQUIRE(value().extent == QSize(55, 80));
        REQUIRE(win.openFile({}));
    }

    static void checkTables(Blue &win, const QTemporaryDir &tmp) {
        REQUIRE(win.openFile({}));
        QTimer::singleShot(40, &win, [] {
            auto dlg = qobject_cast<QDialog *>(QApplication::activeModalWidget());
            REQUIRE(dlg && dlg->findChild<QToolButton *>("tablePreset2"));
            dlg->findChild<QSpinBox *>("tableColumns")->setValue(2);
            dlg->findChild<QToolButton *>("tablePreset2")->click();
            auto color = dlg->findChild<QPushButton *>("tableColor_fill");
            REQUIRE(color && color->menu());
            auto palette = color->menu();
            palette->popup(dlg->mapToGlobal(QPoint(15, 15)));
            REQUIRE(palette->findChildren<QToolButton *>().size() == 60);
            REQUIRE(palette->grab().save("blue-colors.png"));
            for (auto chip : palette->findChildren<QToolButton *>())
                if (chip->toolTip() == "#FFFFFF")
                    chip->click();
            REQUIRE(!palette->isVisible());
            REQUIRE(dlg->grab().save("blue-table.png"));
            dlg->accept();
        });
        win.table();
        auto table = win.edit->textCursor().currentTable();
        REQUIRE(table && table->rows() == 4 && table->columns() == 2);
        REQUIRE(table->format().headerRowCount() == 1);
        auto checkColors = [](QTextTable *grid, Obj style) {
            REQUIRE(blueTable::style(grid->format()) == style);
            for (int r = 0; r < grid->rows(); ++r)
                for (int c = 0; c < grid->columns(); ++c)
                    REQUIRE(grid->cellAt(r, c).format().background().color() == blueTable::rowColor(style, r));
        };
        checkColors(table, blueTable::preset(2));
        table->cellAt(0, 0).firstCursorPosition().insertText("Заголовок");
        QTextCharFormat bold;
        bold.setFontWeight(QFont::Bold);
        table->cellAt(1, 0).firstCursorPosition().insertText("Строка", bold);
        auto row = table->cellAt(1, 0).firstCursorPosition();
        QMenu menu;
        win.edit->tableActions(&menu, row);
        trigger(&menu, "Дублировать строку");
        REQUIRE(table->rows() == 5);
        REQUIRE(table->cellAt(2, 0).firstCursorPosition().block().text() == "Строка");
        REQUIRE(table->cellAt(2, 0).lastCursorPosition().charFormat().font().bold());
        checkColors(table, blueTable::preset(2));
        win.history(false);
        REQUIRE(table->rows() == 4);
        win.edit->setTextCursor(table->cellAt(3, 1).firstCursorPosition());
        QTest::keyClick(win.edit, Qt::Key_Tab);
        REQUIRE(table->rows() == 5);
        checkColors(table, blueTable::preset(2));
        win.history(false);
        REQUIRE(table->rows() == 4);
        auto saved = tmp.filePath("Стили таблиц.docx");
        REQUIRE(win.saveFile(saved) && win.openFile(saved));
        auto found = win.edit->document()->find("Строка");
        table = found.currentTable();
        REQUIRE(table && found.charFormat().font().bold());
        checkColors(table, blueTable::preset(2));
        win.edit->setTextCursor(found);
        QTest::qWait(290);
        REQUIRE(win.grab().save("blue-table-context.png"));
        QTimer::singleShot(40, &win, [] {
            auto dlg = qobject_cast<QDialog *>(QApplication::activeModalWidget());
            REQUIRE(dlg && dlg->findChild<QToolButton *>("tablePreset4"));
            dlg->findChild<QToolButton *>("tablePreset4")->click();
            dlg->findChild<QCheckBox *>("tableBorders")->setChecked(false);
            dlg->accept();
        });
        win.table();
        auto updated = blueTable::preset(4);
        updated["border"] = "none";
        checkColors(table, updated);
        REQUIRE(table->format().border() == 0);
        auto changes = win.source->changes(WordSnapshot(win.edit->document()));
        REQUIRE(changes && changes->size() == 1);
        REQUIRE(changes->first().toObject()["op"] == "patch_table_style");
        win.history(false);
        checkColors(table, blueTable::preset(2));
        win.history(true);
        checkColors(table, updated);
        found.insertText("Новая строка", found.charFormat());
        auto patched = tmp.filePath("Заливка.docx");
        REQUIRE(win.saveFile(patched) && win.source && win.openFile(patched));
        auto replacement = win.edit->document()->find("Новая строка");
        table = replacement.currentTable();
        REQUIRE(table && replacement.charFormat().font().bold());
        checkColors(table, updated);
        QMenu remove;
        win.edit->tableActions(&remove, replacement);
        trigger(&remove, "Удалить таблицу");
        REQUIRE(win.edit->document()->find("Новая строка").isNull());
        win.history(false);
        REQUIRE(win.edit->document()->find("Новая строка").currentTable());
        REQUIRE(win.openFile({}));
    }

    static void checkStories(Blue &win, const QTemporaryDir &tmp) {
        Array parts;
        QByteArray snapshot;
        win.templateSnapshot([&](Engine &doc) {
            parts = doc.request({{"op", "word_stories"}}).toArray();
            snapshot = doc.output("original");
        });
        REQUIRE(parts.size() == 2);
        StoryDialog dialog(&win, parts, true, [] {});
        auto search = dialog.findChild<QLineEdit *>("storySearch");
        auto text = dialog.findChild<QLineEdit *>("storyText");
        auto list = dialog.findChild<QTreeWidget *>("storyList");
        REQUIRE(search && text && list && list->topLevelItemCount() == 2);
        REQUIRE(dialog.edits().isEmpty());
        search->setText("закупки");
        REQUIRE(text->text() == "Закупки");
        text->setText(" Отгрузки & поставки ");
        REQUIRE(dialog.edits().size() == 1);
        search->setText("нет такого текста");
        REQUIRE(!text->isEnabled());
        search->setText("ПРОЕКТ");
        REQUIRE(text->text() == "Проект");
        text->setText("Подписано");
        REQUIRE(dialog.edits().size() == 2);
        search->setText("отгрузки");
        REQUIRE(text->text() == " Отгрузки & поставки ");
        bool refused = false;
        try {
            win.saveStories(snapshot, dialog.edits(), win.path);
        } catch (const QString &) {
            refused = true;
        }
        REQUIRE(refused);
        auto copy = tmp.filePath("Новые колонтитулы.docx");
        win.saveStories(snapshot, dialog.edits(), copy);
        Engine inspect;
        auto after = readWord(inspect, copy);
        REQUIRE(after.info["header"] == " Отгрузки & поставки ");
        REQUIRE(after.info["footer"] == "Подписано");
        auto before = readWord(inspect, win.path);
        REQUIRE(before.info["header"] == "Закупки" && before.info["footer"] == "Проект");
        REQUIRE(!win.modified);
        REQUIRE(inspect.output("original") == snapshot);
        StoryDialog protectedDoc(&win, parts, false, [] {});
        REQUIRE(protectedDoc.findChild<QLineEdit *>("storyText")->isReadOnly());
    }

    static void checkReview(Blue &win, const QTemporaryDir &tmp) {
        REQUIRE(win.openFile({}));
        const QString original = "📦 Заказ принят";
        auto input = tmp.filePath("Заказ.docx");
        auto tracked = tmp.filePath("На согласовании.docx");
        auto accepted = tmp.filePath("Одобрено.docx");
        auto rejected = tmp.filePath("Отклонено.docx");
        win.edit->insertPlainText(original);
        REQUIRE(win.saveFile(input) && win.openFile(input));
        win.edit->setTextCursor(win.edit->document()->find("Заказ"));
        auto range = reviewRange(win.edit->textCursor(), true);
        REQUIRE(range["start"] == 2 && range["end"] == 7);
        std::optional<ReviewSession> review;
        win.templateSnapshot([&](Engine &doc) { review.emplace(win.worker, doc); });
        REQUIRE(review->changes().isEmpty());
        QTimer::singleShot(20, &win, [] {
            auto dialog = QApplication::activeModalWidget();
            REQUIRE(dialog && dialog->objectName() == "proposal");
            auto text = dialog->findChild<QLineEdit *>("proposedText");
            auto author = dialog->findChild<QLineEdit *>("author");
            auto record = dialog->findChild<QDialogButtonBox *>()->button(QDialogButtonBox::Ok);
            REQUIRE(text && author && text->text() == "Заказ" && !record->isEnabled());
            author->setText("Ольга");
            text->setText("Отчёт");
            REQUIRE(record->isEnabled());
            record->click();
        });
        REQUIRE(win.propose(*review));
        REQUIRE(review->changes().size() == 2);
        REQUIRE(review->changes().first().toObject()["author"] == "Ольга");
        bool refused = false;
        try {
            review->saveCopy(input, win.path);
        } catch (const QString &) {
            refused = true;
        }
        REQUIRE(refused);
        review->saveCopy(tracked, win.path);
        Engine inspect;
        inspect.open(tracked, "docx");
        REQUIRE(inspect.request({{"op", "review_changes"}}).toArray().size() == 2);
        {
            ReviewDialog dialog(&win, *review, true, [] {});
            auto rows = dialog.findChild<QTreeWidget *>("reviewList");
            REQUIRE(rows && rows->topLevelItemCount() == 2);
            auto click = [&](QString label) {
                for (auto button : dialog.findChildren<QPushButton *>())
                    if (button->text() == label) {
                        REQUIRE(button->isEnabled());
                        button->click();
                        return;
                    }
                qFatal("Missing review command");
            };
            auto search = dialog.findChild<QLineEdit *>();
            REQUIRE(search);
            search->setText("отчёт");
            REQUIRE(rows->topLevelItemCount() == 1);
            click("Принять");
            REQUIRE(review->changes().size() == 1);
            search->clear();
            click("Отменить");
            REQUIRE(rows->topLevelItemCount() == 2);
            click("Повторить");
            REQUIRE(rows->topLevelItemCount() == 1);
            click("Отменить");
            click("Принять все");
            REQUIRE(review->changes().isEmpty());
            review->saveCopy(accepted, win.path);
            click("Отменить");
            click("Отклонить все");
            REQUIRE(review->changes().isEmpty() && !review->canRedo());
            review->saveCopy(rejected, win.path);
        }
        REQUIRE(!win.modified && win.edit->toPlainText() == original);
        REQUIRE(win.openFile(accepted) && win.edit->toPlainText() == "📦 Отчёт принят");
        REQUIRE(win.openFile(rejected) && win.edit->toPlainText() == original);
        REQUIRE(win.openFile(input) && win.edit->toPlainText() == original);

        // A ruler gesture at zoom creates one undoable paragraph operation.
        win.scale(125);
        QTest::qWait(50);
        auto frame = win.edit->document()->rootFrame()->frameFormat();
        auto start = win.paper->mapFromScene(QPointF(0, 0)).x() +
                     qRound((frame.leftMargin() + win.edit->frameWidth()) * 1.25);
        QTest::mousePress(win.ruler, Qt::LeftButton, Qt::NoModifier, QPoint(start, 5));
        QTest::mouseRelease(win.ruler, Qt::LeftButton, Qt::NoModifier, QPoint(start + 47, 5));
        auto fmt = win.edit->textCursor().blockFormat();
        REQUIRE(qAbs(fmt.textIndent() - 96. / 2.54) < .1);
        REQUIRE(win.source && win.source->changes(WordSnapshot(win.edit->document())));
        win.history(false);
        REQUIRE(!win.modified && qFuzzyIsNull(win.edit->textCursor().blockFormat().textIndent()));
        win.scale(win.percent());

        // Stage multiple unsaved text changes against the saved package.
        // Neither partial failure nor review undo touches the editor's undo.
        auto saved = tmp.filePath("До правок.docx");
        auto resolution = tmp.filePath("После правок.docx");
        const QString before = "📦 Заказ принят\nДоставка завтра";
        REQUIRE(win.openFile({}));
        win.edit->insertPlainText(before);
        REQUIRE(win.saveFile(saved) && win.openFile(saved));
        auto doc = win.edit->document();
        doc->find("Заказ").insertText("Отчёт");
        doc->find("завтра").insertText("сегодня");
        const auto after = win.edit->toPlainText();
        REQUIRE(win.modified && after == "📦 Отчёт принят\nДоставка сегодня");
        auto changes = typedChanges(*win.source, WordSnapshot(doc));
        REQUIRE(changes.size() == 2 && changes.at(0).toObject()["start"] == 2);
        REQUIRE(changes.at(0).toObject()["single_run"].toBool());
        auto requests = trackedRequests(changes, "Олег");
        win.worker.run([&](Engine &current) { review.emplace(win.worker, current); });
        auto invalid = requests;
        invalid[1] = requests.at(0);
        refused = false;
        try {
            review->applySeries(invalid);
        } catch (const QString &) {
            refused = true;
        }
        REQUIRE(refused && !review->dirty() && review->changes().isEmpty());
        review->applySeries(requests);
        REQUIRE(review->changes().size() == 4);
        review->undo();
        REQUIRE(!review->dirty() && review->changes().isEmpty());
        review->redo();
        review->apply({{"op", "review_decision"}, {"accept", true}});
        review->saveCopy(resolution, saved);
        REQUIRE(win.modified && win.edit->toPlainText() == after);
        QTextCharFormat style;
        style.setFontItalic(true);
        doc->find("Отчёт").mergeCharFormat(style);
        refused = false;
        try {
            typedChanges(*win.source, WordSnapshot(doc));
        } catch (const QString &) {
            refused = true;
        }
        REQUIRE(refused);
        while (doc->isUndoAvailable())
            win.history(false);
        REQUIRE(!win.modified && win.edit->toPlainText() == before);
        REQUIRE(win.openFile(resolution) && win.edit->toPlainText() == after);
    }

public:
    static void run(Blue &win, const QString &examples) {
        QTemporaryDir tmp;
        REQUIRE(tmp.isValid());
        // An unexpected modal should fail immediately, including its message
        // in the CI log, instead of timing out during a save.
        bool allowSimplified = false;
        QTimer dialogs;
        QObject::connect(&dialogs, &QTimer::timeout, &win, [&] {
            auto box = qobject_cast<QMessageBox *>(QApplication::activeModalWidget());
            if (!box)
                return;
            if (allowSimplified && box->windowTitle() == "Упрощённая копия") {
                box->button(QMessageBox::Yes)->click();
                return;
            }
            qFatal("Unexpected dialog for %s: %s", qPrintable(win.path), qPrintable(box->text()));
        });
        dialogs.start(40);
        auto file = tmp.filePath("Протокол.docx");
        win.start({});
        win.resize(1240, 820);
        checkRibbonGeometry(win);
        checkTemplate(win);
        checkEditing(win, tmp);
        checkPictures(win, tmp);
        checkTables(win, tmp);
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
        checkReview(win, tmp);
        QFile input(examples + "/word.json");
        REQUIRE(input.open(QIODevice::ReadOnly));
        Engine engine;
        engine.open({}, "docx");
        engine.request(QJsonDocument::fromJson(input.readAll()).object());
        auto note = Obj{{"op", "comment"}, {"anchor", "Сроки"}, {"text", "Проверить <даты>"},
                        {"author", "Анна"}};
        engine.request({{"op", "word"}, {"edits", Array{note}}});
        auto original = tmp.filePath("Материалы к встрече.docx");
        engine.save(original);
        REQUIRE(win.openFile(original));
        REQUIRE(win.edit->toPlainText().contains("Карандаши"));
        win.commentsButton->click();
        REQUIRE(win.commentText->isReadOnly());
        REQUIRE(win.commentText->toPlainText().contains("Анна"));
        REQUIRE(win.commentText->toPlainText().contains("Проверить <даты>"));
        REQUIRE(!win.modified);
        QTest::qWait(300);
        REQUIRE(win.grab().save("blue.png"));
        win.commentsButton->click();
        win.edit->insertPlainText("Итоги. ");
        auto copy = tmp.filePath("Итоги.docx");
        REQUIRE(win.source);
        auto changes = win.source->changes(WordSnapshot(win.edit->document()));
        REQUIRE(changes && changes->size() == 1);
        REQUIRE(changes->first().toObject()["op"] == "patch_text");
        REQUIRE(win.saveFile(copy));
        REQUIRE(win.source);
        auto imported = readWord(engine, copy);
        REQUIRE(imported.info["tables"].toInt() == 1);
        REQUIRE(imported.info["comment_entries"].toArray().first().toObject()["text"] == "Проверить <даты>");
        REQUIRE(imported.info["footer"] == "Отдел снабжения");
        REQUIRE(engine.request({{"op", "text"}}).toString().contains("Итоги."));
        auto cell = win.edit->document()->find("Карандаши");
        REQUIRE(!cell.isNull() && cell.currentTable());
        QTextCharFormat newFont;
        newFont.setFontWeight(QFont::Bold);
        cell.mergeCharFormat(newFont);
        REQUIRE(!win.needsCopy());
        changes = win.source->changes(WordSnapshot(win.edit->document()));
        REQUIRE(changes && changes->size() == 1);
        REQUIRE(changes->first().toObject()["op"] == "patch_cell_format");
        win.history(false);
        cell = win.edit->document()->find("Карандаши");
        cell.insertText("Ручки");
        REQUIRE(!win.needsCopy());
        REQUIRE(win.saveFile(copy));
        REQUIRE(win.source);
        REQUIRE(readWord(engine, copy).info["footer"] == "Отдел снабжения");
        auto rows = engine.request({{"op", "table"}, {"index", 0}}).toArray();
        REQUIRE(rows.at(2).toArray().at(0) == "Ручки");
        // Combine text, run and paragraph edits without losing embedded parts.
        auto title = win.edit->document()->find("встрече");
        REQUIRE(!title.isNull());
        QTextCharFormat accent;
        accent.setFontItalic(true);
        accent.setBackground(wordHighlights()["cyan"]);
        title.mergeCharFormat(accent);
        QTextBlockFormat props;
        props.setProperty(paragraph::KeepNext, true);
        props.setBottomMargin(16.);
        props.setAlignment(Qt::AlignRight);
        title.mergeBlockFormat(props);
        cell = win.edit->document()->find("Ручки");
        REQUIRE(!cell.isNull());
        cell.mergeCharFormat(newFont);
        auto copy2 = tmp.filePath("Оформление.docx");
        REQUIRE(win.saveFile(copy2) && win.source);
        REQUIRE(win.openFile(copy2));
        auto styled = win.edit->document()->find("встрече");
        REQUIRE(!styled.isNull() && styled.charFormat().fontItalic());
        REQUIRE(styled.charFormat().background().color() == QColor(Qt::cyan));
        REQUIRE(styled.blockFormat().boolProperty(paragraph::KeepNext));
        REQUIRE(styled.blockFormat().alignment() & Qt::AlignRight);
        REQUIRE(qAbs(styled.blockFormat().bottomMargin() - 16.) < .1);
        REQUIRE(win.edit->document()->find("Ручки").charFormat().font().bold());
        REQUIRE(win.metadata["footer"] == "Отдел снабжения");
        REQUIRE(win.metadata["comment_entries"].toArray().first().toObject()["author"] == "Анна");
        REQUIRE(readWord(engine, original).info["tables"].toInt() == 1);
        REQUIRE(engine.request({{"op", "table"}, {"index", 0}}).toArray().at(2).toArray().at(0)
                == "Карандаши");
        REQUIRE(win.openFile({}));
        win.edit->insertPlainText("📦 Груз");
        auto cargo = tmp.filePath("Заказ.docx");
        REQUIRE(win.saveFile(cargo) && win.openFile(cargo));
        auto cargoText = win.edit->document()->find("Груз");
        REQUIRE(!cargoText.isNull());
        cargoText.mergeCharFormat(accent);
        changes = win.source->changes(WordSnapshot(win.edit->document()));
        REQUIRE(changes && changes->size() == 1);
        auto span = changes->first().toObject()["spans"].toArray().first().toObject();
        REQUIRE(span["start"].toInt() == 2 && span["end"].toInt() == 6);
        auto cargoCopy = tmp.filePath("Заказ с пометкой.docx");
        REQUIRE(win.saveFile(cargoCopy) && win.source && win.openFile(cargoCopy));
        REQUIRE(win.edit->document()->find("Груз").charFormat().fontItalic());
        REQUIRE(!win.edit->document()->find("📦").charFormat().fontItalic());
        // Trigger the actual menu commands with Qt's offscreen file dialog.
        auto templatePath = tmp.filePath("Бланк.dotx");
        auto templateAction = [&](const QString &label) {
            QAction *command = nullptr;
            for (auto action : win.files->actions())
                if (action->text() == label)
                    command = action;
            REQUIRE(command && command->isEnabled());
            QTimer::singleShot(100, &win, [&] {
                auto dialog = qobject_cast<QFileDialog *>(QApplication::activeModalWidget());
                REQUIRE(dialog);
                dialog->setDirectory(tmp.path());
                dialog->selectFile(QFileInfo(templatePath).fileName());
                if (auto input = dialog->findChild<QLineEdit *>("fileNameEdit"))
                    input->setText(templatePath);
                REQUIRE(QMetaObject::invokeMethod(dialog, "accept", Qt::QueuedConnection));
            });
            command->trigger();
        };
        auto pending = win.edit->document()->find("Груз");
        pending.mergeCharFormat(newFont);
        REQUIRE(win.modified);
        templateAction("Сохранить как шаблон…");
        REQUIRE(win.modified && win.path == cargoCopy);
        QFile pattern(templatePath);
        REQUIRE(pattern.open(QIODevice::ReadOnly));
        const auto patternBytes = pattern.readAll();
        REQUIRE(!patternBytes.isEmpty());
        pattern.close();
        win.history(false);
        REQUIRE(!win.modified);
        templateAction("Создать по шаблону…");
        REQUIRE(win.path.isEmpty() && win.metadata["format"] == "docx");
        auto instance = win.edit->document()->find("Груз");
        REQUIRE(!instance.isNull() && instance.charFormat().font().bold() && instance.charFormat().fontItalic());
        instance.insertText("Товар", instance.charFormat());
        REQUIRE(win.source && !win.needsCopy());
        auto generated = tmp.filePath("Новый заказ.docx");
        REQUIRE(win.saveFile(generated) && win.source && win.openFile(generated));
        REQUIRE(win.edit->toPlainText() == "📦 Товар");
        REQUIRE(pattern.open(QIODevice::ReadOnly) && pattern.readAll() == patternBytes);
        pattern.close();
        // Create via the actual shortcut, edit via the ribbon, then remove
        // the link. A URL may be inspected or changed but never opened.
        REQUIRE(wordLinkUrl("file:///tmp/x").isEmpty());
        REQUIRE(wordLinkUrl("https://user:pass@example.org/").isEmpty());
        REQUIRE(wordLinkUrl("mailto:a@b.test?subject=abc%0D%0A").isEmpty());
        REQUIRE(wordLinkUrl("http://example.org") == "http://example.org");
        QToolButton *linkButton = nullptr;
        for (auto button : win.findChildren<QToolButton *>())
            if (button->text() == "Ссылка")
                linkButton = button;
        REQUIRE(linkButton);
        auto editLink = [&](QString expected, QString next, bool shortcut = false) {
            win.activateWindow();
            win.paper->focusEditor();
            QTest::qWait(70);
            QTimer::singleShot(40, &win, [=] {
                auto dialog = QApplication::activeModalWidget();
                REQUIRE(dialog && dialog->objectName() == "hyperlinkEditor");
                auto address = dialog->findChild<QLineEdit *>("address");
                REQUIRE(address && address->text() == expected);
                if (next.isEmpty()) {
                    auto remove = dialog->findChild<QPushButton *>("unlink");
                    REQUIRE(remove);
                    remove->click();
                } else {
                    auto buttons = dialog->findChild<QDialogButtonBox *>();
                    REQUIRE(buttons);
                    auto ok = buttons->button(QDialogButtonBox::Ok);
                    address->setText("file:///tmp/x");
                    REQUIRE(!ok->isEnabled());
                    address->setText(next);
                    REQUIRE(ok->isEnabled());
                    ok->click();
                }
            });
            if (shortcut)
                QTest::keyClick(win.paper, Qt::Key_K, Qt::ControlModifier);
            else
                linkButton->click();
            REQUIRE(win.modified);
        };
        const QString website = "https://example.org/catalog?a=1&b=2";
        const QString mail = "mailto:support@example.org?subject=Order";
        auto product = win.edit->document()->find("Товар");
        REQUIRE(!product.isNull());
        win.edit->setTextCursor(product);
        editLink({}, website, true);
        REQUIRE(win.edit->textCursor().charFormat().anchorHref() == website);
        changes = win.source->changes(WordSnapshot(win.edit->document()));
        REQUIRE(changes && changes->last().toObject()["op"] == "patch_link");
        REQUIRE(changes->last().toObject()["start"].toInt() == 2);
        REQUIRE(changes->last().toObject()["end"].toInt() == 7);
        auto linkFile = tmp.filePath("Сайт.docx");
        REQUIRE(win.saveFile(linkFile) && win.source && win.openFile(linkFile));
        product = win.edit->document()->find("Товар");
        REQUIRE(product.charFormat().anchorHref() == website && product.charFormat().fontItalic());
        product.setPosition(product.selectionStart() + 1);
        win.edit->setTextCursor(product);
        editLink(website, mail);
        auto mailFile = tmp.filePath("Почта.docx");
        REQUIRE(win.saveFile(mailFile) && win.source && win.openFile(mailFile));
        product = win.edit->document()->find("Товар");
        REQUIRE(product.charFormat().anchorHref() == mail && product.charFormat().font().bold());
        win.edit->setTextCursor(product);
        editLink(mail, {});
        win.history(false);
        REQUIRE(win.edit->document()->find("Товар").charFormat().anchorHref() == mail);
        win.history(true);
        auto noLink = tmp.filePath("Без ссылки.docx");
        REQUIRE(win.saveFile(noLink) && win.source && win.openFile(noLink));
        product = win.edit->document()->find("Товар");
        REQUIRE(!product.isNull() && !product.charFormat().isAnchor() && product.charFormat().fontItalic());
        REQUIRE(win.openFile({}));
        win.edit->insertPlainText("Мой сайт");
        win.edit->setTextCursor(win.edit->document()->find("сайт"));
        editLink({}, website);
        auto freshLink = tmp.filePath("Новая ссылка.docx");
        REQUIRE(win.saveFile(freshLink) && win.openFile(freshLink));
        REQUIRE(win.edit->document()->find("сайт").charFormat().anchorHref() == website);
        auto reviewCommand = [&](QString title) {
            for (auto button : win.findChildren<QToolButton *>())
                if (button->text() == title) {
                    button->click();
                    return;
                }
            qFatal("Missing command: %s", qPrintable(title));
        };
        auto writeComment = [&](QString previous, QString next) {
            win.activateWindow();
            win.paper->focusEditor();
            QTest::qWait(70);
            QTimer::singleShot(40, &win, [=] {
                auto dialog = QApplication::activeModalWidget();
                REQUIRE(dialog && dialog->objectName() == "commentEditor");
                auto author = dialog->findChild<QLineEdit *>("author");
                auto text = dialog->findChild<QLineEdit *>("commentBody");
                auto buttons = dialog->findChild<QDialogButtonBox *>();
                REQUIRE(author && text && buttons && text->text() == previous);
                if (previous.isEmpty())
                    author->setText("Мария");
                else
                    REQUIRE(author->isReadOnly() && author->text() == "Мария");
                auto ok = buttons->button(QDialogButtonBox::Ok);
                text->setText("  ");
                REQUIRE(!ok->isEnabled());
                text->setText(next);
                REQUIRE(ok->isEnabled());
                ok->click();
            });
            if (previous.isEmpty())
                QTest::keyClick(win.paper, Qt::Key_M, Qt::ControlModifier | Qt::AltModifier);
            else
                reviewCommand("Изменить примечание");
            REQUIRE(win.modified && win.commentText->toPlainText().contains(next));
        };
        REQUIRE(win.openFile({}));
        win.edit->insertPlainText("📦 Заказ принят");
        win.edit->setTextCursor(win.edit->document()->find("Заказ"));
        writeComment({}, "Сверить <сумму> & НДС");
        REQUIRE(win.currentComments().size() == 1);
        win.history(false);
        REQUIRE(win.currentComments().isEmpty() && win.edit->toPlainText() == "📦 Заказ принят");
        win.history(true);
        auto memo = tmp.filePath("Примечание.docx");
        REQUIRE(win.saveFile(memo) && win.openFile(memo));
        REQUIRE(win.currentComments().size() == 1);
        reviewCommand("Следующее");
        REQUIRE(win.edit->textCursor().selectedText() == "Заказ");
        writeComment("Сверить <сумму> & НДС", "Сумма верна");
        changes = win.source->changes(WordSnapshot(win.edit->document()));
        REQUIRE(changes && changes->size() == 1);
        auto notePatch = changes->first().toObject();
        REQUIRE(notePatch["op"] == "patch_comment" && notePatch["start"].toInt() == 2 &&
                notePatch["end"].toInt() == 7 && notePatch["expected_text"] == "Сверить <сумму> & НДС");
        auto editedMemo = tmp.filePath("Примечание исправлено.docx");
        REQUIRE(win.saveFile(editedMemo) && win.source && win.openFile(editedMemo));
        REQUIRE(win.commentText->toPlainText().contains("Сумма верна"));
        reviewCommand("Следующее");
        reviewCommand("Удалить примечание");
        REQUIRE(win.currentComments().isEmpty());
        win.history(false);
        REQUIRE(win.currentComments().size() == 1 && !win.modified);
        win.history(true);
        auto withoutMemo = tmp.filePath("Примечание удалено.docx");
        REQUIRE(win.saveFile(withoutMemo) && win.source && win.openFile(withoutMemo));
        REQUIRE(win.currentComments().isEmpty() && win.edit->toPlainText() == "📦 Заказ принят");
        // The text is still pending when the comment is created.
        win.edit->moveCursor(QTextCursor::End);
        win.edit->insertPlainText(" сегодня");
        win.edit->setTextCursor(win.edit->document()->find("сегодня"));
        writeComment({}, "Указать дату");
        changes = win.source->changes(WordSnapshot(win.edit->document()));
        REQUIRE(changes && changes->size() == 2);
        REQUIRE(changes->first().toObject()["op"] == "patch_text");
        REQUIRE(changes->last().toObject()["op"] == "patch_comment");
        auto pendingMemo = tmp.filePath("Примечание к правке.docx");
        REQUIRE(win.saveFile(pendingMemo) && win.source && win.openFile(pendingMemo));
        reviewCommand("Следующее");
        REQUIRE(win.edit->textCursor().selectedText() == "сегодня");
        REQUIRE(win.commentText->toPlainText().contains("Указать дату"));
        REQUIRE(readWord(engine, memo).info["comment_entries"].toArray().first().toObject()["text"]
                == "Сверить <сумму> & НДС");
        win.commentsButton->click();
        auto picture = tmp.filePath("Image.docx");
        auto bytes = pictureSample(picture);
        REQUIRE(win.openFile(picture));
        auto firstBlock = win.edit->document()->begin();
        REQUIRE(firstBlock.text() == QString("Start") + QChar(QChar::ObjectReplacementCharacter) + "End");
        auto frag = firstBlock.begin();
        ++frag;
        REQUIRE(!frag.atEnd() && frag.fragment().charFormat().isImageFormat());
        auto image = frag.fragment().charFormat().toImageFormat();
        REQUIRE(image.width() == 96 && image.height() == 72);
        auto resource = win.edit->document()->resource(QTextDocument::ImageResource, QUrl(image.name()));
        REQUIRE(resource.value<QImage>().size() == QSize(4, 3));
        auto report = win.edit->document()->find("Report");
        REQUIRE(!report.isNull() && report.charFormat().font().bold());
        REQUIRE(report.charFormat().foreground().color() == QColor("#228844"));
        REQUIRE(report.charFormat().fontPointSize() == 15.);
        REQUIRE(report.blockFormat().alignment() & Qt::AlignHCenter);
        auto endRun = win.edit->document()->find("End");
        REQUIRE(!endRun.isNull());
        endRun.mergeCharFormat(accent);
        win.edit->moveCursor(QTextCursor::End);
        win.edit->insertPlainText(" 2026");
        auto imageCopy = tmp.filePath("Image-copy.docx");
        REQUIRE(win.saveFile(imageCopy) && win.source);
        REQUIRE(win.openFile(imageCopy));
        REQUIRE(win.edit->toPlainText().contains("Report 2026"));
        REQUIRE(win.edit->document()->find("End").charFormat().fontItalic());
        auto beforePicture = win.edit->document()->find("Start");
        REQUIRE(!beforePicture.isNull());
        beforePicture.insertText("Begin", beforePicture.charFormat());
        auto changedImage = tmp.filePath("Image-note.docx");
        REQUIRE(win.saveFile(changedImage) && win.source);
        REQUIRE(win.openFile(changedImage));
        REQUIRE(win.edit->document()->begin().text() ==
                QString("Begin") + QChar(QChar::ObjectReplacementCharacter) + "End");
        Engine verify;
        verify.open(changedImage, "docx");
        Package roundTrip(verify.output("original"));
        REQUIRE(roundTrip.part("word/media/tile.png") == bytes);
        REQUIRE(roundTrip.part("word/_rels/document.xml.rels").contains("example.invalid"));
        auto png = tmp.filePath("Рисунок.png");
        writeBytes(png, bytes);
        win.edit->moveCursor(QTextCursor::End);
        win.picture(png);
        REQUIRE(win.modified);
        auto rebuilt = tmp.filePath("Рисунки-в-копии.docx");
        allowSimplified = true;
        REQUIRE(win.saveFile(rebuilt));
        allowSimplified = false;
        REQUIRE(win.openFile(rebuilt));
        REQUIRE(win.edit->toPlainText().count(QChar::ObjectReplacementCharacter) == 2);
        REQUIRE(win.edit->document()->begin().text() ==
                QString("Begin") + QChar(QChar::ObjectReplacementCharacter) + "End");
        REQUIRE(win.edit->document()->lastBlock().text() ==
                QString("Report 2026") + QChar(QChar::ObjectReplacementCharacter));
        REQUIRE(win.openFile({}));
        win.edit->insertPlainText("ABCD");
        auto at = win.edit->textCursor();
        at.setPosition(2);
        win.edit->setTextCursor(at);
        auto invalid = tmp.filePath("Invalid.png");
        writeBytes(invalid, "not a PNG");
        bool rejected = false;
        try {
            win.picture(invalid);
        } catch (const QString &) {
            rejected = true;
        }
        REQUIRE(rejected && win.edit->toPlainText() == "ABCD");
        win.picture(png);
        const auto expected = QString("AB") + QChar(QChar::ObjectReplacementCharacter) + "CD";
        REQUIRE(win.edit->toPlainText() == expected);
        win.history(false);
        REQUIRE(win.edit->toPlainText() == "ABCD");
        win.history(true);
        REQUIRE(win.edit->toPlainText() == expected);
        at.setPosition(2);
        auto selected = TextEditor::pictureAt(at);
        REQUIRE(!selected.isNull());
        QTimer::singleShot(40, &win, [] {
            auto dlg = qobject_cast<QDialog *>(QApplication::activeModalWidget());
            REQUIRE(dlg && dlg->findChild<QSpinBox *>("pictureWidth"));
            dlg->findChild<QSpinBox *>("pictureWidth")->setValue(48);
            dlg->accept();
        });
        win.edit->resizePicture(selected);
        auto inserted = tmp.filePath("Рисунок в строке.docx");
        REQUIRE(win.saveFile(inserted));
        REQUIRE(win.openFile(inserted));
        REQUIRE(win.edit->toPlainText() == expected);
        auto snapshot = wordEdits(win.edit->document(), win.metadata);
        REQUIRE(snapshot.pictures.size() == 1);
        REQUIRE(snapshot.pictures.first().extent == QSize(48, 36));
        REQUIRE(snapshot.pictures.first().image.pixelColor(0, 0) == QColor("#186fac"));
        REQUIRE(win.render("pdf").startsWith("%PDF-"));
        REQUIRE(win.openFile({}));
        REQUIRE(win.edit->toPlainText().isEmpty());
        auto stats = Blue::statistics("Два слова\n📄");
        REQUIRE(stats.words == 3 && stats.letters == 9 && stats.withSpaces == 10);
        auto grid = win.edit->textCursor().insertTable(2, 2, tableStyle());
        auto changeTable = [&](QString label) {
            QMenu menu;
            win.edit->tableActions(&menu, grid->cellAt(0, 0).firstCursorPosition());
            for (auto action : menu.actions()) {
                if (action->text() == label) {
                    REQUIRE(action->isEnabled());
                    action->trigger();
                    return;
                }
            }
            qFatal("Missing action: %s", qPrintable(label));
        };
        changeTable("Вставить строку ниже");
        changeTable("Вставить столбец справа");
        REQUIRE(grid->rows() == 3 && grid->columns() == 3);
        changeTable("Удалить строку");
        changeTable("Удалить столбец");
        REQUIRE(grid->rows() == 2 && grid->columns() == 2);
        win.history(false);
        REQUIRE(grid->columns() == 3);
        auto firstCell = grid->cellAt(0, 0).firstCursorPosition();
        firstCell.insertText("Число ", QTextCharFormat());
        firstCell.insertText("123", accent);
        auto tableFile = tmp.filePath("Строки.docx");
        REQUIRE(win.saveFile(tableFile) && win.openFile(tableFile));
        auto marked = win.edit->document()->find("123");
        REQUIRE(!marked.isNull() && marked.currentTable() && marked.charFormat().fontItalic());
        REQUIRE(marked.charFormat().background().color() == QColor(Qt::cyan));
        REQUIRE(!win.edit->document()->find("Число").charFormat().fontItalic());
        REQUIRE(win.openFile({}));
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
        allowSimplified = true;
        REQUIRE(win.saveFile(tmp.filePath("Копия.docx")));
        allowSimplified = false;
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
        win.edit->insertPlainText("Договор договор договоры\nуплата договора");
        win.needle->setText("договор");
        win.replacement->setText("договор №1");
        win.wholeWords->setChecked(true);
        win.matchCase->setChecked(true);
        REQUIRE(win.replaceAll() == 1);
        REQUIRE(win.edit->toPlainText() == "Договор договор №1 договоры\nуплата договора");
        win.history(false);
        win.matchCase->setChecked(false);
        win.replacement->setText("");
        REQUIRE(win.replaceAll() == 2);
        win.history(false);
        REQUIRE(win.edit->toPlainText() == "Договор договор договоры\nуплата договора");
        win.edit->moveCursor(QTextCursor::Start);
        win.preset({{"paragraph_style", "Heading1"}, {"bold", true}, {"points", 22}});
        win.edit->moveCursor(QTextCursor::End);
        win.preset({{"paragraph_style", "Heading2"}, {"bold", true}, {"points", 16}});
        win.outlineButton->click();
        REQUIRE(win.outline->topLevelItemCount() == 1);
        REQUIRE(win.outline->topLevelItem(0)->childCount() == 1);
        win.outlineSearch->setText("УПЛАТА");
        REQUIRE(!win.outline->topLevelItem(0)->isHidden());
        REQUIRE(!win.outline->topLevelItem(0)->child(0)->isHidden());
        win.outlineSearch->setText("несуществующий раздел");
        REQUIRE(win.outline->topLevelItem(0)->isHidden());
        win.outlineSearch->clear();
        auto headers = documentPage(doc);
        headers["header"] = "Закупки";
        headers["footer"] = "Проект";
        setDocumentPage(doc, headers);
        auto headings = tmp.filePath("Заголовки.docx");
        REQUIRE(win.saveFile(headings));
        REQUIRE(win.openFile(headings));
        REQUIRE(win.metadata["header"] == "Закупки");
        REQUIRE(win.metadata["footer"] == "Проект");
        checkStories(win, tmp);
        REQUIRE(win.outline->topLevelItemCount() == 1);
        REQUIRE(win.outline->topLevelItem(0)->childCount() == 1);
        REQUIRE(doc->begin().blockFormat().stringProperty(paragraph::Style) == "Heading1");
        REQUIRE(doc->lastBlock().blockFormat().stringProperty(paragraph::Style) == "Heading2");
        win.marksButton->click();
        REQUIRE(doc->defaultTextOption().flags().testFlag(QTextOption::ShowTabsAndSpaces));
        win.marksButton->click();
        REQUIRE(!win.modified);
        win.edit->moveCursor(QTextCursor::End);
        QTest::keyClick(win.paper, Qt::Key_Return);
        REQUIRE(doc->lastBlock().blockFormat().stringProperty(paragraph::Style) == "Normal");
        win.history(false);
        REQUIRE(!win.modified);
        win.outlineButton->click();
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
    try {
        BlueTest::run(window, app.arguments().at(1));
    } catch (const QString &error) {
        qFatal("Blue test failed: %s", qPrintable(error));
    }
}
