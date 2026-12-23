#pragma once

// Construct a layout with an independent producer, including an explicit
// break in a run, a soft break and a paragraph property section break.
class LayoutTest {
    static void fixture(const QString &file) {
        const QByteArray xml = R"doc(<?xml version="1.0" encoding="UTF-8"?>
<w:document xmlns:w="http://schemas.openxmlformats.org/wordprocessingml/2006/main">
<w:body>
<w:p><w:pPr><w:pStyle w:val="Cover"/></w:pPr><w:r><w:t>ПРОЕКТ «ОРБИТА»</w:t></w:r></w:p>
<w:p><w:pPr><w:rPr><w:sz w:val="40"/></w:rPr></w:pPr></w:p>
<w:p><w:pPr><w:spacing w:before="2250" w:after="120" w:line="480" w:lineRule="exact"/>
<w:jc w:val="center"/></w:pPr><w:r><w:rPr><w:b/><w:sz w:val="34"/></w:rPr>
<w:t>Динамика измерений</w:t><w:br/><w:t>Отчёт за квартал</w:t></w:r></w:p>
<w:p><w:pPr><w:tabs><w:tab w:val="right" w:pos="8500"/></w:tabs>
<w:spacing w:before="1320" w:line="480" w:lineRule="atLeast"/></w:pPr>
<w:r><w:t>Серия</w:t><w:tab/><w:t>А</w:t><w:noBreakHyphen/><w:t>12</w:t></w:r></w:p>
<w:p><w:pPr><w:spacing w:before="2600"/><w:jc w:val="center"/></w:pPr>
<w:r><w:t>Декабрь 2026</w:t><w:br w:type="page"/></w:r></w:p>
<w:p><w:pPr><w:pStyle w:val="Cover"/></w:pPr><w:r><w:t>Результаты измерений</w:t></w:r></w:p>
<w:p><w:r><w:t xml:space="preserve">Температура   −5 °C    Δt = 2 с    </w:t>
<w:sym w:font="Symbol" w:char="F061"/><w:t xml:space="preserve"> = 45°    </w:t>
<w:sym w:font="Wingdings" w:char="F0FC"/></w:r></w:p>
<w:p><w:r><w:t>В первом блоке</w:t><w:br w:type="page"/><w:t>Второй блок</w:t></w:r></w:p>
<w:p><w:pPr><w:sectPr><w:type w:val="nextPage"/></w:sectPr></w:pPr><w:r><w:t>Конец раздела</w:t></w:r></w:p>
<w:p><w:r><w:t>Последний раздел</w:t></w:r></w:p>
<w:sectPr><w:pgSz w:w="11906" w:h="16838"/><w:pgMar w:left="1134" w:right="1134" w:top="1134"
w:bottom="1134" w:header="567" w:footer="567" w:gutter="0"/></w:sectPr></w:body></w:document>)doc";
        const QMap<QByteArray, QByteArray> content{
            {"word/document.xml",xml},
            {"[Content_Types].xml",R"(<Types xmlns="http://schemas.openxmlformats.org/package/2006/content-types">
             <Default Extension="rels" ContentType="application/vnd.openxmlformats-package.relationships+xml"/>
             <Default Extension="xml" ContentType="application/xml"/>
             <Override PartName="/word/document.xml" ContentType="application/vnd.openxmlformats-officedocument.wordprocessingml.document.main+xml"/>
             <Override PartName="/word/styles.xml" ContentType="application/vnd.openxmlformats-officedocument.wordprocessingml.styles+xml"/>
             </Types>)"},
            {"_rels/.rels",R"(<Relationships xmlns="http://schemas.openxmlformats.org/package/2006/relationships">
             <Relationship Id="office" Type="http://schemas.openxmlformats.org/officeDocument/2006/relationships/officeDocument" Target="word/document.xml"/></Relationships>)"},
            {"word/_rels/document.xml.rels",R"(<Relationships xmlns="http://schemas.openxmlformats.org/package/2006/relationships">
             <Relationship Id="styles" Type="http://schemas.openxmlformats.org/officeDocument/2006/relationships/styles" Target="styles.xml"/></Relationships>)"},
            {"word/styles.xml",R"(<w:styles xmlns:w="http://schemas.openxmlformats.org/wordprocessingml/2006/main">
             <w:docDefaults><w:rPrDefault><w:rPr><w:rFonts w:ascii="Liberation Serif" w:hAnsi="Liberation Serif"/>
             <w:sz w:val="26"/></w:rPr></w:rPrDefault></w:docDefaults>
             <w:style w:type="paragraph" w:styleId="Cover"><w:name w:val="Cover"/>
             <w:pPr><w:spacing w:after="100"/><w:jc w:val="center"/></w:pPr>
             <w:rPr><w:b/><w:color w:val="224E80"/><w:sz w:val="32"/></w:rPr></w:style></w:styles>)"}};
        auto package = zip_open(QFile::encodeName(file).constData(), ZIP_CREATE | ZIP_EXCL, nullptr);
        REQUIRE(package);
        for (auto it = content.begin(); it != content.end(); ++it) {
            auto src = zip_source_buffer(package, it.value().constData(), it.value().size(), 0);
            REQUIRE(src && zip_file_add(package, it.key().constData(), src, 0) >= 0);
        }
        REQUIRE(zip_close(package) == 0);
    }
public:
    static void ribbon(Blue &win) {
        auto tabs = win.ribbonTabs();
        auto stack = win.findChild<QStackedWidget *>("tools");
        REQUIRE(stack && tabs);
        const auto size = win.QWidget::size();
        const auto initial = tabs->currentIndex();
        auto check = [&](const QString &title, const QString &left, const QString &right, const QString &file) {
            int index = 0;
            while (index < tabs->count() && tabs->tabText(index) != title)
                ++index;
            REQUIRE(index < tabs->count());
            tabs->setCurrentIndex(index);
            auto area = qobject_cast<QScrollArea *>(stack->currentWidget());
            REQUIRE(area);
            for (int w : {850, 1240, 1600}) {
                win.resize(w, size.height());
                QTest::qWait(55);
                QMap<QString, QRect> rects;
                for (auto button : area->widget()->findChildren<QToolButton *>("big")) {
                    REQUIRE(button->isVisible());
                    const QRect rect(button->mapTo(area->widget(), {}), button->size());
                    REQUIRE(area->widget()->rect().contains(rect));
                    for (const auto &other : rects)
                        REQUIRE(!other.intersects(rect));
                    rects.insert(button->text(),rect);
                }
                REQUIRE(rects.contains(left) && rects.contains(right));
                const auto a = rects.value(left), b = rects.value(right);
                qInfo() << "Ribbon row" << title << w << a << b;
                REQUIRE(a.right() < b.left() && qAbs(a.center().y() - b.center().y()) <= 1);
                REQUIRE(area->verticalScrollBar()->maximum() == 0);
                for (auto label : area->findChildren<QLabel *>("groupTitle"))
                    REQUIRE(label->mapTo(area->viewport(), QPoint(0, label->height())).y()
                            <= area->viewport()->height());
                if (w == 1600)
                    REQUIRE(area->horizontalScrollBar()->maximum() == 0);
                if (w == 1240) {
                    REQUIRE(win.grab(QRect(0, 0, win.width(), area->mapTo(&win, QPoint(0, area->height())).y())).save(file));
                }
            }
        };
        check("Разметка", "Отступы и интервалы", "Табуляция", "blue-layout-ribbon.png");
        check("Вид", "По ширине", "Одна страница", "blue-view-ribbon.png");
        tabs->setCurrentIndex(initial);
        win.resize(size);
        QTest::qWait(60);
    }

    static void run(Blue &win, const QTemporaryDir &tmp) {
        auto file = tmp.filePath("Пример разметки.docx");
        fixture(file);
        REQUIRE(win.openFile(file));
        auto edit = win.edit;
        auto doc = edit->document();
        win.togglePages(true);
        win.fitPage(true);
        REQUIRE(win.percent()*edit->pageHeight/100 <= win.paper->viewport()->height());
        int whole=win.percent();
        win.fitPage(false);
        REQUIRE(win.percent() >= whole);
        win.setZoom(80);
        win.paper->verticalScrollBar()->setValue(win.paper->verticalScrollBar()->minimum());
        QTest::qWait(55);
        auto page = [&](QString value) {
            auto cursor = doc->find(value);
            REQUIRE(!cursor.isNull());
            return qFloor(doc->documentLayout()->blockBoundingRect(cursor.block()).top()/edit->pageHeight)+1;
        };
        REQUIRE(doc->firstBlock().next().charFormat().fontPointSize()==20);
        auto title = doc->find("Динамика").block();
        REQUIRE(title.blockFormat().lineHeightType()==QTextBlockFormat::FixedHeight);
        REQUIRE(qAbs(title.blockFormat().lineHeight()-32)<.01);
        REQUIRE(title.text().contains(QChar::LineSeparator));
        auto line = doc->find("Серия").block();
        REQUIRE(line.blockFormat().lineHeightType()==QTextBlockFormat::MinimumHeight);
        REQUIRE(line.blockFormat().tabPositions().size()==1);
        REQUIRE(line.blockFormat().tabPositions().first().type==QTextOption::RightTab);
        REQUIRE(line.text().contains(QChar(0x2011)));
        REQUIRE(doc->toPlainText().contains("α = 45°    ✓"));
        REQUIRE(page("Декабрь")==1 && page("Результаты")==2);
        REQUIRE(page("В первом")==2 && page("Второй блок")==3 && page("Последний")==4);
        REQUIRE(doc->pageCount()==4);
        REQUIRE(win.vertical->isVisible());
        REQUIRE(win.grab().save("blue-ruler.png"));
        auto margin = [&](QString key) {return documentPage(doc)["margins_mm"].toObject()[key].toDouble();};
        auto point = [&](double y) {return QPoint(15,win.paper->mapFromScene(QPointF(0,y+edit->frameWidth())).y());};
        auto top = point(doc->rootFrame()->frameFormat().topMargin());
        auto r = win.vertical;
        QTest::mousePress(r,Qt::LeftButton,Qt::NoModifier,top);
        QTest::mouseRelease(r,Qt::LeftButton,Qt::NoModifier,top+QPoint(0,30));
        REQUIRE(qAbs(margin("top")-30)<.2 && margin("bottom")<21);
        win.history(false);
        REQUIRE(!win.modified && qAbs(margin("top")-20)<.2);
        win.setZoom(125);
        win.paper->centerOn(350,edit->pageHeight);
        QTest::qWait(30);
        auto bottom=point(edit->pageHeight-doc->rootFrame()->frameFormat().bottomMargin());
        QTest::mousePress(r,Qt::LeftButton,Qt::NoModifier,bottom);
        QTest::keyClick(r,Qt::Key_Escape);
        QTest::mouseRelease(r,Qt::LeftButton,Qt::NoModifier,bottom-QPoint(0,47));
        REQUIRE(!win.modified);
        QTest::mousePress(r,Qt::LeftButton,Qt::NoModifier,bottom);
        QTest::mouseRelease(r,Qt::LeftButton,Qt::NoModifier,bottom-QPoint(0,47));
        REQUIRE(qAbs(margin("bottom")-30)<.2);
        win.history(false);
        win.togglePages(false);
        REQUIRE(r->isHidden());
        win.togglePages(true);
        win.setZoom(100);
        REQUIRE(!win.modified && doc->pageCount()==4);
        REQUIRE(win.openFile({}));
        QTextCursor c(doc);
        QTextBlockFormat spacing;
        spacing.setLineHeight(24,QTextBlockFormat::FixedHeight);
        QTextOption::Tab stop;
        stop.type=QTextOption::RightTab;
        stop.position=320;
        spacing.setTabPositions({stop});
        c.setBlockFormat(spacing);
        c.insertText("План\tСводка");
        QTextCharFormat empty;
        empty.setFontPointSize(21);
        c.insertBlock(QTextBlockFormat(),empty);
        c.insertBlock();
        c.insertText("Вывод");
        const auto written=tmp.filePath("Интервалы.docx");
        REQUIRE(win.saveFile(written) && win.openFile(written));
        auto first=doc->firstBlock().blockFormat();
        REQUIRE(first.tabPositions().size()==1 && qAbs(first.tabPositions().first().position-320.)<.1);
        REQUIRE(first.lineHeightType()==QTextBlockFormat::FixedHeight && qAbs(first.lineHeight()-24.)<.1);
        REQUIRE(doc->firstBlock().next().charFormat().fontPointSize()==21);
        first.setLineHeight(32,QTextBlockFormat::MinimumHeight);
        first.setTabPositions({});
        QTextCursor(doc->firstBlock()).setBlockFormat(first);
        const auto updated=tmp.filePath("Другие интервалы.docx");
        REQUIRE(win.saveFile(updated) && win.source && win.openFile(updated));
        auto fixed=doc->firstBlock().blockFormat();
        REQUIRE(fixed.tabPositions().isEmpty() && fixed.lineHeightType()==QTextBlockFormat::MinimumHeight);
        REQUIRE(qAbs(fixed.lineHeight()-32.)<.1);
        REQUIRE(win.openFile({}));
        const auto mixed=qEnvironmentVariable("RUSTY_TEST_LAYOUT");
        if (!mixed.isEmpty()) {
            REQUIRE(win.openFile(mixed));
            QTest::qWait(100);
            REQUIRE(doc->pageCount()==2);
            REQUIRE(page("Наблюдения на станции")==1 && page("Данные измерений")==2);
            REQUIRE(doc->find("Серия А").block().text().contains(QChar('\t')));
            REQUIRE(doc->toPlainText().contains("Δt = 3 с"));
            int objects=0;
            bool hasTable=false;
            for (auto block=doc->begin();block.isValid();block=block.next()) {
                objects+=block.text().count(QChar::ObjectReplacementCharacter);
                hasTable |= QTextCursor(block).currentTable()!=nullptr;
            }
            REQUIRE(objects==2 && hasTable);
            REQUIRE(win.openFile({}));
            qInfo()<<"Mixed DOCX layout OK";
        }
        qInfo()<<"Word cover, line metrics, tabs, symbols, page and section breaks, vertical ruler and undo OK";
    }
};
