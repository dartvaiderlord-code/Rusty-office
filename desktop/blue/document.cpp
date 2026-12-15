#include "document.h"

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
    auto bytes = engine.output("original");
    data.hash = QCryptographicHash::hash(bytes, QCryptographicHash::Sha256);
    Package zip(std::move(bytes));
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
                if (stream.name() == "pageBreakBefore")
                    para["new_page"] = true;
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

static QTextCharFormat character(Obj run) {
    QTextCharFormat f;
    if (run["family"].isString())
        f.setFontFamily(run["family"].toString());
    if (run["points"].isDouble())
        f.setFontPointSize(qBound(1., run["points"].toDouble(), 500.));
    if (run["bold"].toBool())
        f.setFontWeight(QFont::Bold);
    f.setFontItalic(run["italic"].toBool());
    f.setFontUnderline(run["underline"].toBool());
    f.setFontStrikeOut(run["strike"].toBool());
    QColor color("#" + run["color"].toString());
    if (color.isValid())
        f.setForeground(color);
    return f;
}

void displayWord(QTextDocument *doc, const WordData &data) {
    doc->setUndoRedoEnabled(false);
    doc->clear();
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
        fmt.setBottomMargin(9);
        auto align = block["alignment"].toString();
        if (align == "center")
            fmt.setAlignment(Qt::AlignCenter);
        if (align == "right")
            fmt.setAlignment(Qt::AlignRight);
        if (align == "justify")
            fmt.setAlignment(Qt::AlignJustify);
        if (block["new_page"].toBool())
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
        if (text != block["text"].toString())
            c.insertText(block["text"].toString(), QTextCharFormat());
        else
            for (auto r : runs) {
                auto run = r.toObject();
                c.insertText(run["text"].toString(), character(run));
            }
    }
    doc->setUndoRedoEnabled(true);
    doc->setModified(false);
}

static Obj fontInfo(QTextCharFormat fmt) {
    Obj font{{"bold", fmt.fontWeight() >= QFont::Bold},
             {"italic", fmt.fontItalic()},
             {"strike", fmt.fontStrikeOut()},
             {"underline", fmt.fontUnderline()},
             {"family", fmt.fontFamily().isEmpty() ? QString("Liberation Sans") : fmt.fontFamily()},
             {"points", fmt.fontPointSize() > 0 ? fmt.fontPointSize() : 12.}};
    if (fmt.foreground().style() != Qt::NoBrush)
        font["color"] = fmt.foreground().color().name().mid(1);
    return font;
}

// Send the entire snapshot as one transaction, never one kernel call per key.
Array wordEdits(QTextDocument *doc, const Obj &metadata) {
    Array edits{Obj{{"op", "page"}, {"width_mm", 210}, {"height_mm", 297}, {"margin_mm", 20}}};
    for (QString key : {"header", "footer"})
        if (!metadata[key].toString().isEmpty())
            edits.append(Obj{{"op", key}, {"text", metadata[key]}});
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
        if (first)
            edits.append(Obj{{"op", "paragraph"}, {"text", ""}, {"align", side}});
        if (fmt.lineHeightType() == QTextBlockFormat::ProportionalHeight && fmt.lineHeight() != 100)
            edits.append(Obj{
                {"op", "paragraph_style"}, {"paragraph", index}, {"line_spacing", fmt.lineHeight() / 100.}});
        ++index;
    }
    return edits;
}
