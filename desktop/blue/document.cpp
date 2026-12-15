#include "document.h"
#include "equation.h"
#include "office.h"

// Keep page settings in the document so they participate in native Qt undo.
static const int PageProperty = QTextFormat::UserProperty + 1;
Obj documentPage(QTextDocument *document) {
    return document->rootFrame()->frameFormat().property(PageProperty).toJsonObject();
}
void setDocumentPage(QTextDocument *document, const Obj &setup) {
    auto root = document->rootFrame();
    auto frame = root->frameFormat();
    frame.setProperty(PageProperty, setup);
    auto margins = setup["margins_mm"].toObject();
    const double scale = 96. / 25.4;
    frame.setLeftMargin(margins["left"].toDouble(20) * scale);
    frame.setRightMargin(margins["right"].toDouble(20) * scale);
    frame.setTopMargin(margins["top"].toDouble(20) * scale);
    frame.setBottomMargin(margins["bottom"].toDouble(20) * scale);
    root->setFrameFormat(frame);
}
static Obj sectionPage(const Obj &section) {
    double width = section["width_mm"].toDouble(210);
    double height = section["height_mm"].toDouble(297);
    Obj setup{{"paper", "a4"}, {"orientation", width > height ? "landscape" : "portrait"}};
    for (QString name : {"a3", "a4", "a5", "letter", "legal"}) {
        auto size = paperSize({{"paper", name}, {"orientation", setup.value("orientation")}});
        if (qAbs(width - size.width()) < 1 && qAbs(height - size.height()) < 1)
            setup["paper"] = name;
    }
    auto margins = section["margins_mm"].toObject();
    for (QString key : {"left", "right", "top", "bottom"})
        margins[key] = margins.value(key).toDouble(20);
    setup["margins_mm"] = margins;
    return setup;
}

// Paragraphs and tables have separate indexes in v1. Read the original
// sequence and paragraph hints without loading external relationships.
static QMap<QString, bool> numbering(const QByteArray &xml) {
    QXmlStreamReader stream(xml);
    QMap<QString, bool> definitions, lists;
    QString abstractId, num;
    while (!stream.atEnd()) {
        stream.readNext();
        if (!stream.isStartElement())
            continue;
        auto attrs = stream.attributes();
        auto value = attrs.value("w:val").toString();
        if (stream.name() == "abstractNum")
            abstractId = attrs.value("w:abstractNumId").toString();
        if (stream.name() == "numFmt" && !definitions.contains(abstractId))
            definitions[abstractId] = value != "bullet";
        if (stream.name() == "num")
            num = attrs.value("w:numId").toString();
        if (stream.name() == "abstractNumId")
            lists[num] = definitions.value(value);
    }
    return lists;
}

WordData readWord(Engine &engine, const QString &path) {
    WordData data;
    data.info = engine.open(path, "docx");
    if (path.isEmpty())
        return data;
    auto sections = engine.request({{"op", "sections"}}).toArray();
    auto page = sectionPage(sections.isEmpty() ? Obj{} : sections.last().toObject());
    auto bytes = engine.output("original");
    data.hash = QCryptographicHash::hash(bytes, QCryptographicHash::Sha256);
    Package zip(std::move(bytes));
    // Recognize the standard counter we generate, without turning its
    // placeholder text into a static footer on each subsequent save.
    auto footer = data.info["footer"].toString();
    if (footer.endsWith("Стр.  / ")) {
        const auto xml = zip.part("word/footer1.xml", 4 << 20);
        if (xml.contains("w:instr=\"PAGE\"") && xml.contains("w:instr=\"NUMPAGES\"")) {
            footer.chop(QString("Стр.  / ").size());
            data.info["footer"] = footer;
            page["page_numbers"] = true;
        }
    }
    data.info["page"] = page;
    auto lists = numbering(zip.part("word/numbering.xml", 4 << 20));
    int count = data.info["paragraphs"].toInt(), p = 0, t = 0;
    Array paragraphs;
    QXmlStreamReader stream(zip.part("word/document.xml", 64 << 20));
    while (!stream.atEnd()) {
        stream.readNext();
        if (!stream.isStartElement())
            continue;
        if (stream.name() == "tbl") {
            auto rows = engine.request({{"op", "table"}, {"index", t++}});
            data.blocks.append(Obj{{"table", rows}});
            stream.skipCurrentElement();
        } else if (stream.name() == "p" && p < count) {
            if (p % 10000 == 0)
                paragraphs = engine.request({{"op", "paragraphs"}, {"start", p}, {"count", 10000}}).toArray();
            auto para = paragraphs.at(p++ % 10000).toObject();
            int depth = 1;
            while (depth && !stream.atEnd()) {
                stream.readNext();
                if (stream.isEndElement())
                    --depth;
                if (!stream.isStartElement())
                    continue;
                ++depth;
                auto attrs = stream.attributes();
                if (stream.name() == "numId")
                    para["numbered"] = lists.value(attrs.value("w:val").toString());
                if (stream.name() == "spacing" && attrs.value("w:lineRule") == "auto")
                    para["spacing"] = attrs.value("w:line").toInt() / 240.;
            }
            data.blocks.append(para);
        }
    }
    if (stream.hasError() || p != count || t != data.info["tables"].toInt())
        throw QString("Структура DOCX не поддерживается редактором Blue.");
    return data;
}

QTextTableFormat tableStyle() {
    QTextTableFormat style;
    style.setBorder(1);
    style.setBorderBrush(QColor("#9aacc4"));
    style.setBorderStyle(QTextFrameFormat::BorderStyle_Solid);
    style.setBorderCollapse(true);
    style.setCellPadding(7);
    style.setCellSpacing(0);
    style.setWidth(QTextLength(QTextLength::PercentageLength, 100));
    return style;
}

QTextCharFormat character(Obj run) {
    QTextCharFormat f;
    if (run["family"].isString())
        f.setFontFamily(run["family"].toString());
    if (run["points"].isDouble())
        f.setFontPointSize(qBound(1., run["points"].toDouble(), 500.));
    if (run["bold"].isBool())
        f.setFontWeight(run["bold"].toBool() ? QFont::Bold : QFont::Normal);
    f.setFontItalic(run["italic"].toBool());
    f.setFontUnderline(run["underline"].toBool());
    f.setFontStrikeOut(run["strike"].toBool());
    QColor color("#" + run["color"].toString());
    if (color.isValid())
        f.setForeground(color);
    if (run["script"] == "superscript")
        f.setVerticalAlignment(QTextCharFormat::AlignSuperScript);
    if (run["script"] == "subscript")
        f.setVerticalAlignment(QTextCharFormat::AlignSubScript);
    if (run["highlight"] == "yellow")
        f.setBackground(Qt::yellow);
    return f;
}

void displayWord(QTextDocument *doc, const WordData &data) {
    doc->setUndoRedoEnabled(false);
    doc->clear();
    setDocumentPage(doc, data.info.contains("page") ? data.info["page"].toObject() : sectionPage({}));
    QTextCursor c(doc);
    bool next = false;
    QTextList *list = nullptr;
    for (auto entry : data.blocks) {
        auto block = entry.toObject();
        if (block.contains("table")) {
            auto rows = block["table"].toArray();
            if (rows.isEmpty() || rows.first().toArray().isEmpty())
                continue;
            auto table = c.insertTable(rows.size(), rows.first().toArray().size(), tableStyle());
            for (int i = 0; i < rows.size(); ++i) {
                auto cells = rows.at(i).toArray();
                for (int j = 0; j < cells.size(); ++j)
                    table->cellAt(i, j).firstCursorPosition().insertText(cells.at(j).toString());
            }
            c.setPosition(table->lastPosition() + 1);
            list = nullptr;
            next = false;
            continue;
        }
        QTextBlockFormat fmt;
        auto format = block["format"].toObject();
        fmt.setBottomMargin(format["after_pt"].toDouble(6.75) * 4 / 3);
        fmt.setTopMargin(format["before_pt"].toDouble() * 4 / 3);
        fmt.setTextIndent(format["first_line_pt"].toDouble() * 4 / 3);
        fmt.setLeftMargin(format["left_pt"].toDouble() * 4 / 3);
        fmt.setRightMargin(format["right_pt"].toDouble() * 4 / 3);
        auto align = block["alignment"].toString();
        if (align == "center")
            fmt.setAlignment(Qt::AlignCenter);
        if (align == "right")
            fmt.setAlignment(Qt::AlignRight);
        if (align == "justify")
            fmt.setAlignment(Qt::AlignJustify);
        if (block["page_break_before"].toBool())
            fmt.setPageBreakPolicy(QTextFormat::PageBreak_AlwaysBefore);
        double spacing = block["spacing"].toDouble(1.0);
        fmt.setLineHeight(qBound(50., spacing * 100., 500.), QTextBlockFormat::ProportionalHeight);
        if (next)
            c.insertBlock(fmt, QTextCharFormat());
        else
            c.setBlockFormat(fmt);
        next = true;
        if (block.contains("numbered")) {
            auto type = block["numbered"].toBool() ? QTextListFormat::ListDecimal : QTextListFormat::ListDisc;
            if (list && list->format().style() == type)
                list->add(c.block());
            else
                list = c.createList(type);
        } else
            list = nullptr;
        auto runs = block["runs"].toArray();
        QString text;
        for (auto run : runs)
            text += run.toObject()["text"].toString();
        auto math = block["equations"].toArray();
        if (math.isEmpty() && text != block["text"].toString()) {
            c.insertText(block["text"].toString(), QTextCharFormat());
        } else {
            int m = 0;
            for (int i = 0; i <= runs.size(); ++i) {
                while (m < math.size() && math.at(m).toObject()["before_run"].toInt() == i)
                    equations::insert(c, math.at(m++).toObject());
                if (i < runs.size()) {
                    auto run = runs.at(i).toObject();
                    c.insertText(run["text"].toString(), character(run));
                }
            }
        }
    }
    doc->setUndoRedoEnabled(true);
    doc->setModified(false);
}

Obj fontInfo(QTextCharFormat fmt) {
    Obj font{{"bold", fmt.fontWeight() >= QFont::Bold},
             {"italic", fmt.fontItalic()},
             {"strike", fmt.fontStrikeOut()},
             {"underline", fmt.fontUnderline()},
             {"family", fmt.fontFamily().isEmpty() ? QString("Liberation Sans") : fmt.fontFamily()},
             {"points", fmt.fontPointSize() > 0 ? fmt.fontPointSize() : 12.}};
    if (fmt.foreground().style() != Qt::NoBrush)
        font["color"] = fmt.foreground().color().name().mid(1);
    if (fmt.verticalAlignment() == QTextCharFormat::AlignSuperScript)
        font["script"] = "superscript";
    if (fmt.verticalAlignment() == QTextCharFormat::AlignSubScript)
        font["script"] = "subscript";
    if (fmt.background().style() != Qt::NoBrush && fmt.background().color() == QColor(Qt::yellow))
        font["highlight"] = "yellow";
    return font;
}

// Send the entire snapshot as one transaction, never one kernel call per key.
Array wordEdits(QTextDocument *doc, const Obj &metadata) {
    auto setup = documentPage(doc);
    bool numbers = setup.take("page_numbers").toBool();
    Array edits{Obj{{"op", "page_setup"}, {"setup", setup}}};
    for (QString key : {"header", "footer"})
        if (!metadata[key].toString().isEmpty())
            edits.append(Obj{{"op", key}, {"text", metadata[key]}});
    if (numbers)
        edits.append(Obj{{"op", "page_numbers"}, {"total", true}, {"prefix", "Стр. "}, {"align", "right"}});
    int index = 0;
    auto root = doc->rootFrame();
    for (auto it = root->begin(); !it.atEnd(); ++it) {
        if (auto table = qobject_cast<QTextTable *>(it.currentFrame())) {
            Array rows;
            for (int i = 0; i < table->rows(); ++i) {
                Array cells;
                for (int j = 0; j < table->columns(); ++j) {
                    auto cell = table->cellAt(i, j);
                    auto range = cell.firstCursorPosition();
                    range.setPosition(cell.lastPosition(), QTextCursor::KeepAnchor);
                    cells.append(range.selectedText().replace(QChar::ParagraphSeparator, '\n'));
                }
                rows.append(cells);
            }
            edits.append(Obj{{"op", "table"}, {"rows", rows}});
            continue;
        }
        auto block = it.currentBlock();
        auto fmt = block.blockFormat();
        auto align = fmt.alignment();
        QString side = align & Qt::AlignHCenter   ? "center"
                       : align & Qt::AlignRight   ? "right"
                       : align & Qt::AlignJustify ? "justify"
                                                  : "left";
        bool numbered = block.textList() != nullptr;
        bool first = true;
        for (auto f = block.begin(); !f.atEnd(); ++f) {
            auto frag = f.fragment();
            auto text = frag.text().replace(QChar::LineSeparator, '\n');
            if (equations::isEquation(frag.charFormat()) &&
                text.contains(QChar::ObjectReplacementCharacter)) {
                if (first) {
                    bool newPage = fmt.pageBreakPolicy() & QTextFormat::PageBreak_AlwaysBefore;
                    edits.append(
                        Obj{{"op", "paragraph"}, {"text", ""}, {"align", side}, {"new_page", newPage}});
                    first = false;
                }
                auto latex = frag.charFormat().stringProperty(equations::Source);
                for (auto ch : text) {
                    if (ch == QChar::ObjectReplacementCharacter)
                        edits.append(Obj{{"op", "equation"}, {"paragraph", index}, {"latex", latex}});
                    else
                        edits.append(Obj{{"op", "append_run"}, {"paragraph", index}, {"text", QString(ch)}});
                }
                continue;
            }
            auto font = fontInfo(frag.charFormat());
            if (first && numbered) {
                edits.append(
                    Obj{{"op", "list_item"},
                        {"text", text},
                        {"numbered", block.textList()->format().style() == QTextListFormat::ListDecimal}});
                edits.append(Obj{{"op", "format_run"}, {"paragraph", index}, {"run", 0}, {"font", font}});
            } else if (first) {
                edits.append(
                    Obj{{"op", "paragraph"},
                        {"text", text},
                        {"font", font},
                        {"align", side},
                        {"new_page", bool(fmt.pageBreakPolicy() & QTextFormat::PageBreak_AlwaysBefore)}});
            } else
                edits.append(Obj{{"op", "append_run"}, {"paragraph", index}, {"text", text}, {"font", font}});
            first = false;
        }
        bool newPage = fmt.pageBreakPolicy() & QTextFormat::PageBreak_AlwaysBefore;
        if (first)
            edits.append(Obj{{"op", "paragraph"}, {"text", ""}, {"align", side}, {"new_page", newPage}});
        else if (numbered && newPage)
            edits.append(Obj{{"op", "page_break"}, {"paragraph", index}, {"enabled", true}});
        Obj format;
        if (fmt.lineHeightType() == QTextBlockFormat::ProportionalHeight && fmt.lineHeight() != 100)
            format["line_spacing"] = fmt.lineHeight() / 100.;
        if (fmt.topMargin())
            format["before_pt"] = fmt.topMargin() * .75;
        if (fmt.hasProperty(QTextFormat::BlockBottomMargin))
            format["after_pt"] = fmt.bottomMargin() * .75;
        if (fmt.textIndent())
            format["first_line_pt"] = fmt.textIndent() * .75;
        if (fmt.leftMargin())
            format["left_pt"] = fmt.leftMargin() * .75;
        if (fmt.rightMargin())
            format["right_pt"] = fmt.rightMargin() * .75;
        if (!format.isEmpty())
            edits.append(Obj{{"op", "paragraph_format"}, {"paragraph", index}, {"format", format}});
        ++index;
    }
    return edits;
}
