#pragma once

// A standalone WordprocessingML fixture, independent of the Rust writer.
// The default column count in the rectangular API cannot describe its
// two-dimensional merges or the style inheritance in styles.xml.
namespace blueTableTests {
inline void sample(const QString &path) {
    const QByteArray document = R"xml(<w:document xmlns:w="http://schemas.openxmlformats.org/wordprocessingml/2006/main">
<w:body>
<w:p><w:r><w:rPr><w:b/><w:sz w:val="32"/><w:color w:val="153A63"/></w:rPr><w:t>План поставок</w:t></w:r></w:p>
<w:p><w:pPr><w:spacing w:after="180"/></w:pPr><w:r><w:t>Апрель   •   Северный и Южный склады</w:t></w:r></w:p>
<w:tbl>
 <w:tblPr><w:tblStyle w:val="Ocean"/><w:tblW w:w="4500" w:type="pct"/><w:jc w:val="center"/>
 <w:tblLook w:val="0460" w:firstRow="1" w:lastRow="1" w:noHBand="0" w:noVBand="1"/></w:tblPr>
 <w:tblGrid><w:gridCol w:w="2100"/><w:gridCol w:w="3000"/><w:gridCol w:w="1300"/><w:gridCol w:w="1300"/></w:tblGrid>
 <w:tr><w:trPr><w:tblHeader/><w:trHeight w:val="600"/></w:trPr>
  <w:tc><w:tcPr><w:gridSpan w:val="2"/></w:tcPr><w:p><w:r><w:t>Склад и товар</w:t></w:r></w:p></w:tc>
  <w:tc><w:p><w:r><w:t>План</w:t></w:r></w:p></w:tc><w:tc><w:p><w:r><w:t>Факт</w:t></w:r></w:p></w:tc>
 </w:tr>
 <w:tr><w:trPr><w:trHeight w:val="540" w:hRule="atLeast"/></w:trPr>
  <w:tc><w:tcPr><w:vMerge w:val="restart"/><w:vAlign w:val="center"/></w:tcPr><w:p><w:r><w:t>Северный</w:t></w:r></w:p></w:tc>
  <w:tc><w:tcPr><w:tcBorders><w:right w:val="single" w:sz="16" w:color="1E7A8D"/></w:tcBorders></w:tcPr>
   <w:p><w:r><w:t>Керамика</w:t></w:r></w:p></w:tc>
  <w:tc><w:tcPr><w:tcBorders><w:left w:val="single" w:sz="4" w:color="888888"/></w:tcBorders></w:tcPr>
   <w:p><w:pPr><w:jc w:val="right"/></w:pPr><w:r><w:t>37</w:t></w:r></w:p></w:tc>
  <w:tc><w:p><w:pPr><w:jc w:val="right"/></w:pPr><w:r><w:t>42</w:t></w:r></w:p></w:tc>
 </w:tr>
 <w:tr>
  <w:tc><w:tcPr><w:vMerge/></w:tcPr><w:p/></w:tc>
  <w:tc><w:p><w:r><w:t>Посуда</w:t></w:r></w:p><w:p><w:r><w:rPr><w:i/><w:sz w:val="18"/>
   <w:color w:val="416281"/></w:rPr><w:t>Хрупкий груз</w:t></w:r></w:p></w:tc>
  <w:tc><w:p><w:pPr><w:jc w:val="right"/></w:pPr><w:r><w:t>28</w:t></w:r></w:p></w:tc>
  <w:tc><w:p><w:pPr><w:jc w:val="right"/></w:pPr><w:r><w:t>30</w:t></w:r></w:p></w:tc>
 </w:tr>
 <w:tr><w:tc><w:p><w:r><w:t>Южный</w:t></w:r></w:p></w:tc>
  <w:tc><w:tcPr><w:tcMar><w:start w:w="180" w:type="dxa"/></w:tcMar></w:tcPr><w:p><w:r><w:t>Текстиль</w:t></w:r></w:p></w:tc>
  <w:tc><w:p><w:pPr><w:jc w:val="right"/></w:pPr><w:r><w:t>15</w:t></w:r></w:p></w:tc>
  <w:tc><w:tcPr><w:shd w:val="clear" w:fill="CDEEE2"/></w:tcPr><w:p><w:pPr><w:jc w:val="right"/></w:pPr><w:r><w:t>16</w:t></w:r></w:p></w:tc>
 </w:tr>
 <w:tr><w:tc><w:tcPr><w:gridSpan w:val="2"/></w:tcPr><w:p><w:r><w:t>Всего, коробок</w:t></w:r></w:p></w:tc>
  <w:tc><w:p><w:pPr><w:jc w:val="right"/></w:pPr><w:r><w:t>80</w:t></w:r></w:p></w:tc>
  <w:tc><w:p><w:pPr><w:jc w:val="right"/></w:pPr><w:r><w:t>88</w:t></w:r></w:p></w:tc>
 </w:tr>
</w:tbl>
<w:p><w:pPr><w:spacing w:before="300"/></w:pPr><w:r><w:rPr><w:b/></w:rPr><w:t>Ответственные за приёмку</w:t></w:r></w:p>
<w:tbl><w:tblPr><w:tblW w:w="6000" w:type="dxa"/><w:jc w:val="end"/></w:tblPr>
 <w:tblGrid><w:gridCol w:w="3600"/><w:gridCol w:w="2400"/></w:tblGrid>
 <w:tr><w:tc><w:p><w:r><w:t>Северный склад</w:t></w:r></w:p></w:tc><w:tc><w:p><w:r><w:t>Волкова</w:t></w:r></w:p></w:tc></w:tr>
 <w:tr><w:tc><w:p><w:r><w:t>Южный склад</w:t></w:r></w:p></w:tc><w:tc><w:p><w:r><w:t>Лебедев</w:t></w:r></w:p></w:tc></w:tr>
</w:tbl>
<w:sectPr><w:pgSz w:w="11906" w:h="16838"/><w:pgMar w:top="1134" w:bottom="1134" w:left="1134" w:right="1134"
 w:header="567" w:footer="567" w:gutter="0"/></w:sectPr></w:body></w:document>)xml";
    const QByteArray styles = R"xml(<w:styles xmlns:w="http://schemas.openxmlformats.org/wordprocessingml/2006/main">
<w:style w:type="table" w:styleId="BaseGrid"><w:name w:val="Grid"/>
 <w:tblPr><w:tblBorders>
 <w:top w:val="single" w:sz="10" w:color="365F8A"/><w:bottom w:val="double" w:sz="12" w:color="365F8A"/>
 <w:left w:val="single" w:sz="4" w:color="94ACC7"/><w:right w:val="single" w:sz="4" w:color="94ACC7"/>
 <w:insideH w:val="single" w:sz="4" w:color="94ACC7"/><w:insideV w:val="single" w:sz="4" w:color="94ACC7"/>
 </w:tblBorders><w:tblCellMar><w:top w:w="90" w:type="dxa"/><w:bottom w:w="90" w:type="dxa"/>
 <w:start w:w="120" w:type="dxa"/><w:end w:w="120" w:type="dxa"/></w:tblCellMar></w:tblPr></w:style>
<w:style w:type="table" w:styleId="Ocean"><w:name w:val="Ocean"/><w:basedOn w:val="BaseGrid"/>
 <w:tblStylePr w:type="firstRow"><w:pPr><w:jc w:val="center"/></w:pPr>
 <w:rPr><w:b/><w:color w:val="FFFFFF"/></w:rPr><w:tcPr><w:shd w:fill="365F8A" w:themeFill="accent1"/>
 <w:vAlign w:val="center"/></w:tcPr></w:tblStylePr>
 <w:tblStylePr w:type="band1Horz"><w:tcPr><w:shd w:fill="EAF3FF"/></w:tcPr></w:tblStylePr>
 <w:tblStylePr w:type="lastRow"><w:rPr><w:b/></w:rPr><w:tcPr><w:shd w:fill="CDDEF1"/></w:tcPr></w:tblStylePr>
</w:style></w:styles>)xml";
    QMap<QByteArray, QByteArray> parts{
        {"[Content_Types].xml", R"xml(<Types xmlns="http://schemas.openxmlformats.org/package/2006/content-types">
          <Default Extension="rels" ContentType="application/vnd.openxmlformats-package.relationships+xml"/>
          <Default Extension="xml" ContentType="application/xml"/>
          <Override PartName="/word/document.xml" ContentType="application/vnd.openxmlformats-officedocument.wordprocessingml.document.main+xml"/>
          <Override PartName="/word/styles.xml" ContentType="application/vnd.openxmlformats-officedocument.wordprocessingml.styles+xml"/>
          <Override PartName="/word/theme/theme1.xml" ContentType="application/vnd.openxmlformats-officedocument.theme+xml"/>
          </Types>)xml"},
        {"_rels/.rels", R"xml(<Relationships xmlns="http://schemas.openxmlformats.org/package/2006/relationships">
          <Relationship Id="rId1" Type="http://schemas.openxmlformats.org/officeDocument/2006/relationships/officeDocument" Target="word/document.xml"/>
          </Relationships>)xml"},
        {"word/_rels/document.xml.rels", R"xml(<Relationships xmlns="http://schemas.openxmlformats.org/package/2006/relationships">
          <Relationship Id="rId1" Type="http://schemas.openxmlformats.org/officeDocument/2006/relationships/styles" Target="styles.xml"/>
          <Relationship Id="rId2" Type="http://schemas.openxmlformats.org/officeDocument/2006/relationships/theme" Target="theme/theme1.xml"/>
          </Relationships>)xml"},
        {"word/theme/theme1.xml", R"xml(<a:theme xmlns:a="http://schemas.openxmlformats.org/drawingml/2006/main" name="Ocean">
           <a:themeElements><a:clrScheme name="Ocean"><a:accent1><a:srgbClr val="205786"/></a:accent1></a:clrScheme></a:themeElements>
           </a:theme>)xml"},
        {"word/document.xml", document}, {"word/styles.xml", styles}};
    auto zip = zip_open(QFile::encodeName(path).constData(), ZIP_CREATE | ZIP_EXCL, nullptr);
    REQUIRE(zip);
    for (auto it = parts.cbegin(); it != parts.cend(); ++it) {
        auto source = zip_source_buffer(zip, it.value().constData(), it.value().size(), 0);
        REQUIRE(source && zip_file_add(zip, it.key().constData(), source, 0) >= 0);
    }
    REQUIRE(zip_close(zip) == 0);
}

inline QVector<QTextTable *> tables(QTextDocument *doc) {
    QVector<QTextTable *> result;
    for (auto it = doc->rootFrame()->begin(); !it.atEnd(); ++it)
        if (auto table = qobject_cast<QTextTable *>(it.currentFrame()))
            result.append(table);
    return result;
}

inline void apache(Blue &win, QTextDocument *doc) {
    const auto path = qEnvironmentVariable("RUSTY_TEST_TABLES");
    if (path.isEmpty())
        return;
    auto open = [&](QString name) {
        REQUIRE(win.openFile(QDir(path).filePath(name)));
        doc->documentLayout()->documentSize();
        return tables(doc);
    };
    auto list = open("TestTableColumns.docx");
    REQUIRE(list.size() == 2 && list.last()->columns() == 4);
    REQUIRE(list.last()->cellAt(1, 2).columnSpan() == 2);
    REQUIRE(blueTable::tableRect(list.first()).width() > blueTable::tableRect(list.last()).width() + 100);
    list = open("TestTableCellAlign.docx");
    REQUIRE(list.size() == 1);
    auto grid = list.first();
    REQUIRE(grid->cellAt(0, 1).format().verticalAlignment() == QTextCharFormat::AlignBottom);
    REQUIRE(grid->cellAt(1, 0).format().verticalAlignment() == QTextCharFormat::AlignMiddle);
    REQUIRE(qAbs(blueTable::tableRect(grid).height() - 2500. / 15.) < 12.);
    list = open("table-alignment.docx");
    REQUIRE(list.size() == 6);
    auto first = blueTable::tableRect(list.at(0)), middle = blueTable::tableRect(list.at(3));
    auto last = blueTable::tableRect(list.at(4));
    REQUIRE(first.left() < middle.left() && middle.left() < last.left());
    REQUIRE(qAbs((first.left() + last.left()) / 2. - middle.left()) < 2.);
    REQUIRE(qAbs(last.right() - doc->pageSize().width() + doc->rootFrame()->frameFormat().rightMargin()) < 4.);
    REQUIRE(qAbs(blueTable::tableRect(list.at(5)).left() - last.left()) < 2.);
    list = open("table-indent.docx");
    REQUIRE(list.size() == 7);
    auto left = blueTable::tableRect(list.first()).left();
    REQUIRE(qAbs(blueTable::tableRect(list.at(1)).left() - left - 732. / 15.) < 2.);
    REQUIRE(qAbs(blueTable::tableRect(list.at(6)).left() - left + 500. / 15.) < 2.);
    REQUIRE(qAbs(blueTable::tableRect(list.at(3)).left() - left) < 1.);
    qInfo() << "Apache POI table layouts OK";
}

inline void run(Blue &win, QTextDocument *doc, const QTemporaryDir &tmp) {
    auto path = tmp.filePath("Поставки.docx");
    sample(path);
    REQUIRE(win.openFile(path));
    QTest::qWait(270);
    auto list = tables(doc);
    REQUIRE(list.size() == 2);
    auto grid = list.first(), plain = list.last();
    REQUIRE(grid->rows() == 5 && grid->columns() == 4);
    REQUIRE(grid->cellAt(0, 0).columnSpan() == 2);
    REQUIRE(grid->cellAt(1, 0).rowSpan() == 2);
    REQUIRE(grid->cellAt(2, 1).firstCursorPosition().block().text() == "Посуда");
    REQUIRE(grid->cellAt(2, 1).lastCursorPosition().block().text() == "Хрупкий груз");
    REQUIRE(doc->find("Хрупкий груз").charFormat().fontItalic());
    REQUIRE(doc->find("Склад и товар").charFormat().font().bold());
    REQUIRE(doc->find("Склад и товар").blockFormat().alignment() & Qt::AlignHCenter);
    REQUIRE(doc->find("Склад и товар").charFormat().foreground().color() == QColor("#FFFFFF"));
    REQUIRE(grid->format().headerRowCount() == 1);
    auto cell = [&](int row, int column) { return grid->cellAt(row, column).format().toTableCellFormat(); };
    REQUIRE(cell(0, 0).background().color() == QColor("#205786"));
    REQUIRE(cell(1, 1).background().color() == QColor("#EAF3FF"));
    REQUIRE(cell(3, 3).background().color() == QColor("#CDEEE2"));
    REQUIRE(cell(1, 1).rightBorderBrush().color() == QColor("#1E7A8D"));
    REQUIRE(cell(1, 1).rightBorder() == cell(1, 2).leftBorder());
    REQUIRE(cell(1, 2).leftBorderBrush().color() == QColor("#1E7A8D"));
    REQUIRE(qAbs(cell(3, 1).leftPadding() - 12.) < .1);
    REQUIRE(cell(4, 0).bottomBorderStyle() == QTextFrameFormat::BorderStyle_Double);
    REQUIRE(plain->format().border() == 0.);
    REQUIRE(plain->cellAt(0, 0).format().toTableCellFormat().topBorder() == 0.);
    REQUIRE(qAbs(blueTable::tableRect(plain).width() - 400.) < 4.);
    auto width = blueTable::tableRect(grid).width();
    REQUIRE(qAbs(width - blueTable::pageWidth(grid) * blueTable::pixelsPerCm * .9) < 6.);
    REQUIRE(qAbs(blueTable::tableRect(grid).center().x() - doc->pageSize().width() * .5) < 4.);
    auto widths = blueTable::columnWidths(grid);
    REQUIRE(widths.size() == 4 && qAbs(widths.at(0) / widths.at(1) - .7) < .02);
    REQUIRE(qAbs(widths.at(2) - widths.at(3)) < .02);
    REQUIRE(win.grab().save("blue-word-tables.png"));

    WordSnapshot original(doc);
    auto replacement = blueTable::preset(3);
    blueTable::apply(grid, replacement);
    REQUIRE(cell(1, 1).background().color() == blueTable::rowColor(replacement, 1));
    REQUIRE(cell(3, 3).background().color() == QColor("#CDEEE2"));
    doc->undo();
    auto unchanged = original.changes(WordSnapshot(doc));
    REQUIRE(unchanged && unchanged->isEmpty());
    auto page = documentPage(doc);
    auto margins = page.value("margins_mm").toObject();
    margins["right"] = 32.;
    page["margins_mm"] = margins;
    setDocumentPage(doc, page);
    REQUIRE(blueTable::tableRect(grid).width() < width - 32.);
    auto changes = original.changes(WordSnapshot(doc));
    REQUIRE(changes && changes->size() == 1 && changes->first().toObject()["op"] == "patch_page_setup");
    doc->undo();
    REQUIRE(qAbs(blueTable::tableRect(grid).width() - width) < 1.);
    changes = original.changes(WordSnapshot(doc));
    REQUIRE(changes && changes->isEmpty());
    doc->redo();

    auto target = doc->find("Волкова");
    REQUIRE(!target.isNull());
    target.insertText("Миронова");
    changes = original.changes(WordSnapshot(doc));
    REQUIRE(changes && changes->size() == 2);
    REQUIRE(changes->last().toObject()["table"] == 1);
    auto updated = tmp.filePath("Новые поля.docx");
    REQUIRE(win.saveFile(updated) && win.openFile(updated));
    REQUIRE(!doc->find("Миронова").isNull());
    REQUIRE(tables(doc).first()->cellAt(1, 0).rowSpan() == 2);
    REQUIRE(blueTable::tableRect(tables(doc).first()).width() < width - 32.);
    REQUIRE(qAbs(documentPage(doc)["margins_mm"].toObject()["right"].toDouble() - 32.) < .1);
    auto draft = wordEdits(doc, {});
    for (auto entry : draft.edits) {
        auto table = entry.toObject().value("rows").toArray();
        if (table.size() == 5) {
            REQUIRE(table.at(0).toArray().at(1).toString().isEmpty());
            REQUIRE(table.at(2).toArray().at(0).toString().isEmpty());
        }
    }
    apache(win, doc);
    REQUIRE(win.openFile({}));
    qInfo() << "Word table layout and round trip OK";
}
} // namespace blueTableTests
