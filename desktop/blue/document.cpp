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

namespace {
const QString relNs = "http://schemas.openxmlformats.org/officeDocument/2006/relationships";
const QString strictRelNs = "http://purl.oclc.org/ooxml/officeDocument/relationships";

QImage decodePicture(QByteArray &bytes, qint64 &pixelsLeft, bool orient) {
    QByteArray codec;
    if (bytes.startsWith("\x89PNG\r\n\x1a\n"))
        codec = "png";
    else if (bytes.startsWith("\xff\xd8\xff"))
        codec = "jpeg";
    else
        return {};
    QBuffer buffer(&bytes);
    buffer.open(QIODevice::ReadOnly);
    QImageReader reader(&buffer, codec);
    reader.setAutoDetectImageFormat(false);
    auto size = reader.size();
    qint64 pixels = qint64(size.width()) * size.height();
    if (size.isEmpty() || size.width() > 4096 || size.height() > 4096 ||
        pixels > 8'000'000 || pixels > pixelsLeft)
        return {};
    pixelsLeft -= pixels;
    reader.setAutoTransform(orient);
    auto image = reader.read();
    if (image.isNull() || (image.size() != size && (!orient || image.size() != size.transposed())))
        return {};
    return image.convertToFormat(QImage::Format_ARGB32_Premultiplied);
}

// Decode in the worker. Never hand a file name or producer-supplied URL to
// Qt. Only package-local pictures in the main document story are supported.
class InlinePictures {
    const Package &zip;
    QVector<QImage> &images;
    QHash<QString, QString> links;
    QHash<QString, int> loaded;
    int bytesLeft = 32 << 20;
    qint64 pixelsLeft = 20'000'000;
    int drawingsLeft = 256;

    int decode(const QString &path) {
        if (loaded.contains(path))
            return loaded.value(path);
        loaded.insert(path, -1);
        QByteArray bytes;
        try {
            bytes = zip.part(path, qMin(bytesLeft, 8 << 20));
        } catch (const QString &) {
            return -1;
        }
        bytesLeft -= bytes.size();
        auto image = decodePicture(bytes, pixelsLeft, false);
        if (image.isNull())
            return -1;
        images.append(image);
        return loaded[path] = images.size() - 1;
    }

public:
    InlinePictures(const Package &package, QVector<QImage> &out) : zip(package), images(out) {
        QByteArray xml;
        try {
            xml = zip.part("word/_rels/document.xml.rels", 4 << 20);
        } catch (const QString &) {
            return;
        }
        QXmlStreamReader stream(xml);
        const QRegularExpression media(R"(^(?:/word/)?media/[a-zA-Z0-9_.-]+\.(?:png|jpe?g)$)",
                                       QRegularExpression::CaseInsensitiveOption);
        while (!stream.atEnd()) {
            stream.readNext();
            if (!stream.isStartElement() || stream.name() != "Relationship")
                continue;
            const auto attrs = stream.attributes();
            auto type = attrs.value("Type").toString();
            auto path = attrs.value("Target").toString();
            auto mode = attrs.value("TargetMode").toString();
            if ((!mode.isEmpty() && mode != "Internal") ||
                (type != relNs + "/image" && type != strictRelNs + "/image") ||
                path.size() > 512 || !media.match(path).hasMatch())
                continue;
            auto id = attrs.value("Id").toString();
            if (!id.isEmpty())
                links.insert(id, path.startsWith('/') ? path.mid(1) : "word/" + path);
        }
        if (stream.hasError())
            links.clear();
    }

    void read(QXmlStreamReader &stream, int offset, Array &placements) {
        if (links.isEmpty() || drawingsLeft <= 0) {
            stream.skipCurrentElement();
            return;
        }
        while (stream.readNextStartElement()) {
            if (drawingsLeft-- <= 0 || stream.name() != "inline") {
                stream.skipCurrentElement();
                continue;
            }
            QString id;
            double width = 0, height = 0;
            int depth = 1;
            while (depth && !stream.atEnd()) {
                stream.readNext();
                if (stream.isEndElement())
                    --depth;
                if (!stream.isStartElement())
                    continue;
                ++depth;
                auto attrs = stream.attributes();
                if (depth == 2 && stream.name() == "extent") {
                    width = attrs.value("cx").toLongLong() / 9525.;
                    height = attrs.value("cy").toLongLong() / 9525.;
                } else if (stream.name() == "blip") {
                    id = attrs.value(relNs, "embed").toString();
                    if (id.isEmpty())
                        id = attrs.value(strictRelNs, "embed").toString();
                }
            }
            if (!links.contains(id) || width < 1 || height < 1 || width > 3200 || height > 3200)
                continue;
            int index = decode(links.value(id));
            if (index >= 0)
                placements.append(Obj{{"offset", offset}, {"index", index}, {"width", width}, {"height", height}});
        }
    }
};

QString imageName(int index) {
    return QString("blue-picture:/%1").arg(index);
}
} // namespace

QImage loadPictureFile(const QString &path) {
    QFile file(path);
    if (!QFileInfo(path).isFile() || !file.open(QIODevice::ReadOnly))
        throw QString("Не удалось открыть выбранный рисунок.");
    auto bytes = file.read((8 << 20) + 1);
    if (file.error() != QFileDevice::NoError || bytes.size() > (8 << 20) || !file.atEnd())
        throw QString("Не удалось прочитать файл. Допустимый размер рисунка — до 8 МиБ.");
    qint64 pixels = 8'000'000;
    auto image = decodePicture(bytes, pixels, true);
    if (image.isNull())
        throw QString("Выберите PNG или JPEG до 8 мегапикселей и не более 4096 пикселей по каждой стороне.");
    return image;
}

Array WordDraft::encodedPictures() const {
    Array result;
    if (pictures.size() > 256)
        throw QString("В одном документе можно сохранить до 256 рисунков.");
    qint64 pixels = 0;
    int bytes = 0;
    for (const auto &item : pictures) {
        const auto &image = item.image;
        pixels += qint64(image.width()) * image.height();
        if (pixels > 20'000'000)
            throw QString("Суммарное разрешение рисунков превышает 20 мегапикселей.");
        QByteArray png;
        QBuffer buffer(&png);
        // Only encode pixels. Drop any file-specific metadata, paths and
        // orientation tags (orientation has already been applied on import).
        QImage view(image.constBits(), image.width(), image.height(), image.bytesPerLine(), image.format());
        if (!buffer.open(QIODevice::WriteOnly) || image.isNull() || !view.save(&buffer, "PNG"))
            throw QString("Не удалось записать рисунок в PNG. Изменения остались в редакторе.");
        if (png.size() > (8 << 20))
            throw QString("После преобразования в PNG рисунок превышает 8 МиБ. Выберите меньший файл.");
        bytes += png.size();
        if (bytes > (32 << 20))
            throw QString("Суммарный размер рисунков в PNG превышает 32 МиБ.");
        result.append(Obj{{"paragraph", item.paragraph}, {"run", item.run},
                          {"width_px", item.extent.width()}, {"height_px", item.extent.height()},
                          {"png", QString::fromLatin1(png.toBase64())}});
    }
    return result;
}

WordData readWord(Engine &engine, const QString &path) {
    WordData data;
    data.info = engine.open(path, "docx");
    if (path.isEmpty())
        return data;
    if (data.info["comments"].toInt() > 0)
        data.info["comment_entries"] = engine.request({{"op", "comments"}});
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
    InlinePictures pictures(zip, data.images);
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
            const auto ns = stream.namespaceUri().toString();
            int depth = 1, offset = 0;
            Array placements;
            while (depth && !stream.atEnd()) {
                stream.readNext();
                if (stream.isEndElement())
                    --depth;
                if (!stream.isStartElement())
                    continue;
                ++depth;
                auto attrs = stream.attributes();
                if (stream.namespaceUri() == ns && stream.name() == "drawing") {
                    pictures.read(stream, offset, placements);
                    --depth;
                    continue;
                }
                if (stream.namespaceUri() == ns && stream.name() == "t") {
                    offset += stream.readElementText(QXmlStreamReader::SkipChildElements).size();
                    --depth;
                    continue;
                }
                if (stream.namespaceUri() == ns && ((stream.name() == "tab" && !attrs.hasAttribute("w:val")) ||
                                                     stream.name() == "br" || stream.name() == "cr"))
                    ++offset;
                if (stream.name() == "numId")
                    para["numbered"] = lists.value(attrs.value("w:val").toString());
                if (stream.name() == "spacing" && attrs.value("w:lineRule") == "auto")
                    para["spacing"] = attrs.value("w:line").toInt() / 240.;
            }
            if (!placements.isEmpty() && offset == para["text"].toString().size() &&
                para["equations"].toArray().isEmpty())
                para["pictures"] = placements;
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
    if (run["all_caps"].toBool())
        f.setFontCapitalization(QFont::AllUppercase);
    else if (run["small_caps"].toBool())
        f.setFontCapitalization(QFont::SmallCaps);
    if (run["highlight"] == "yellow")
        f.setBackground(Qt::yellow);
    return f;
}

void displayWord(QTextDocument *doc, const WordData &data) {
    doc->setUndoRedoEnabled(false);
    doc->clear();
    auto page = data.info.contains("page") ? data.info["page"].toObject() : sectionPage({});
    for (QString key : {"header", "footer"})
        page[key] = data.info.value(key).toString();
    setDocumentPage(doc, page);
    for (int i = 0; i < data.images.size(); ++i)
        doc->addResource(QTextDocument::ImageResource, QUrl(imageName(i)), data.images.at(i));
    QTextCursor c(doc);
    bool next = false;
    int tableIndex = 0;
    QTextList *list = nullptr;
    for (auto entry : data.blocks) {
        auto block = entry.toObject();
        if (block.contains("table")) {
            auto rows = block["table"].toArray();
            auto style = tableStyle();
            style.setProperty(paragraph::Source, ++tableIndex);
            if (rows.isEmpty() || rows.first().toArray().isEmpty())
                continue;
            auto table = c.insertTable(rows.size(), rows.first().toArray().size(), style);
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
        fmt.setProperty(paragraph::Source, block["index"].toInt() + 1);
        fmt.setProperty(paragraph::Style, block["style"].toString());
        if (format["keep_next"].isBool())
            fmt.setProperty(paragraph::KeepNext, format["keep_next"].toBool());
        if (format["keep_together"].isBool())
            fmt.setProperty(paragraph::KeepTogether, format["keep_together"].toBool());
        if (format["widow_control"].isBool())
            fmt.setProperty(paragraph::WidowControl, format["widow_control"].toBool());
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
        double spacing = block["spacing"].toDouble(format["line_spacing"].toDouble(1.0));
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
        int start = c.position();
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
        int inserted = 0;
        const int end = c.position();
        for (auto item : block["pictures"].toArray()) {
            auto picture = item.toObject();
            int pos = start + picture["offset"].toInt();
            if (pos > end)
                continue;
            QTextImageFormat image;
            image.setName(imageName(picture["index"].toInt()));
            image.setWidth(picture["width"].toDouble());
            image.setHeight(picture["height"].toDouble());
            c.setPosition(pos + inserted);
            c.insertImage(image);
            ++inserted;
        }
        if (inserted)
            c.setPosition(end + inserted);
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
    if (fmt.fontCapitalization() == QFont::AllUppercase)
        font["all_caps"] = true;
    if (fmt.fontCapitalization() == QFont::SmallCaps)
        font["small_caps"] = true;
    if (fmt.background().style() != Qt::NoBrush && fmt.background().color() == QColor(Qt::yellow))
        font["highlight"] = "yellow";
    return font;
}

// Collect on the GUI thread. All PNG encoding and the two-step build run
// on a disposable worker handle before any save to disk.
WordDraft wordEdits(QTextDocument *doc, const Obj &metadata) {
    auto setup = documentPage(doc);
    bool numbers = setup.take("page_numbers").toBool();
    WordDraft draft;
    auto &edits = draft.edits;
    for (QString key : {"header", "footer"}) {
        const auto text = setup.take(key).toString(metadata[key].toString());
        if (!text.isEmpty())
            edits.append(Obj{{"op", key}, {"text", text}});
    }
    edits.prepend(Obj{{"op", "page_setup"}, {"setup", setup}});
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
                    if (range.selectedText().contains(QChar::ObjectReplacementCharacter))
                        throw QString("Перенесите рисунки и уравнения за пределы таблицы перед сохранением.");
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
        bool first = true, hasMath = false;
        int runs = 0, initialPictures = draft.pictures.size();
        for (auto f = block.begin(); !f.atEnd(); ++f) {
            auto frag = f.fragment();
            if (frag.charFormat().isImageFormat()) {
                auto image = frag.charFormat().toImageFormat();
                if (!image.name().startsWith("blue-picture:/") ||
                    frag.text().count(QChar::ObjectReplacementCharacter) != frag.length())
                    throw QString("Рисунок не поддерживается. Изменения остались в редакторе.");
                auto resource = doc->resource(QTextDocument::ImageResource, QUrl(image.name()));
                auto pixels = resource.value<QImage>();
                if (pixels.isNull())
                    throw QString("Рисунок недоступен. Изменения остались в редакторе.");
                for (int n = 0; n < frag.length(); ++n)
                    draft.pictures.append(WordDraft::Picture{index, runs,
                        QSize(qMax(1, qRound(image.width())), qMax(1, qRound(image.height()))), pixels});
                continue;
            }
            auto text = frag.text().replace(QChar::LineSeparator, '\n');
            if (equations::isEquation(frag.charFormat()) &&
                text.contains(QChar::ObjectReplacementCharacter)) {
                hasMath = true;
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
            ++runs;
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
        if (hasMath && draft.pictures.size() != initialPictures)
            throw QString("Разместите рисунок и уравнение в разных абзацах.");
        bool newPage = fmt.pageBreakPolicy() & QTextFormat::PageBreak_AlwaysBefore;
        if (first)
            edits.append(Obj{{"op", "paragraph"}, {"text", ""}, {"align", side}, {"new_page", newPage}});
        else if (numbered && newPage)
            edits.append(Obj{{"op", "page_break"}, {"paragraph", index}, {"enabled", true}});
        const auto style = fmt.stringProperty(paragraph::Style);
        if (paragraph::level(style) || style == "Normal")
            edits.append(Obj{{"op", "paragraph_style"}, {"paragraph", index}, {"style", style}});
        Obj format;
        if (fmt.hasProperty(paragraph::KeepNext))
            format["keep_next"] = fmt.boolProperty(paragraph::KeepNext);
        if (fmt.hasProperty(paragraph::KeepTogether))
            format["keep_together"] = fmt.boolProperty(paragraph::KeepTogether);
        if (fmt.hasProperty(paragraph::WidowControl))
            format["widow_control"] = fmt.boolProperty(paragraph::WidowControl);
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
    return draft;
}

int paragraph::level(const QString &style) {
    static const QRegularExpression heading("^(?:Heading|Заголовок) *([1-9])$",
                                            QRegularExpression::CaseInsensitiveOption);
    return heading.match(style).captured(1).toInt();
}

WordSnapshot::WordSnapshot(QTextDocument *doc) : setup(documentPage(doc)) {
    for (auto it = doc->rootFrame()->begin(); !it.atEnd(); ++it) {
        Block b;
        if (auto table = qobject_cast<QTextTable *>(it.currentFrame())) {
            b.columns = table->columns();
            b.format = table->formatIndex();
            b.index = table->format().property(paragraph::Source).toInt() - 1;
            for (int i = 0; i < table->rows(); ++i)
                for (int j = 0; j < b.columns; ++j) {
                    auto cell = table->cellAt(i, j);
                    auto range = cell.firstCursorPosition();
                    range.setPosition(cell.lastPosition(), QTextCursor::KeepAnchor);
                    b.pieces.append(range.selectedText());
                    // A plain cell text patch cannot carry new character or
                    // paragraph formatting. Record run boundaries by format.
                    for (auto block = range.document()->findBlock(cell.firstPosition());
                         block.isValid() && block.position() <= cell.lastPosition(); block = block.next()) {
                        b.formats.append(-1);
                        b.formats.append(block.blockFormatIndex());
                        int previous = -1;
                        for (auto f = block.begin(); !f.atEnd(); ++f) {
                            int format = f.fragment().charFormatIndex();
                            if (previous != format)
                                b.formats.append(format);
                            previous = format;
                        }
                    }
                }
        } else {
            auto block = it.currentBlock();
            auto fmt = block.blockFormat();
            b.index = fmt.intProperty(paragraph::Source) - 1;
            b.format = block.blockFormatIndex();
            b.defaultFont = block.charFormatIndex();
            if (auto list = block.textList())
                b.list = list->formatIndex();
            for (auto f = block.begin(); !f.atEnd(); ++f) {
                auto fragment = f.fragment();
                // Inserting into the middle of a run can split Qt's storage
                // without changing formatting. Compare visible spans only.
                int format = fragment.charFormatIndex();
                if (!b.formats.isEmpty() && b.formats.last() == format)
                    b.pieces.last().append(fragment.text());
                else {
                    b.pieces.append(fragment.text());
                    b.formats.append(format);
                }
            }
        }
        blocks.append(std::move(b));
    }
}

std::optional<Array> WordSnapshot::changes(const WordSnapshot &next) const {
    if (setup != next.setup || blocks.size() != next.blocks.size())
        return {};
    Array edits;
    for (int i = 0; i < blocks.size(); ++i) {
        const auto &a = blocks.at(i);
        const auto &b = next.blocks.at(i);
        if (a.index != b.index || a.format != b.format || a.list != b.list || a.columns != b.columns)
            return {};
        if (a.columns) {
            if (a.pieces.size() != b.pieces.size() || a.formats != b.formats)
                return {};
            for (int j = 0; j < a.pieces.size(); ++j) {
                const auto &from = a.pieces.at(j);
                const auto &text = b.pieces.at(j);
                if (from != text) {
                    if (a.index < 0 || from.contains(QChar::ParagraphSeparator) ||
                        text.contains(QChar::ParagraphSeparator))
                        return {};
                    edits.append(Obj{{"op", "patch_cell"}, {"table", a.index}, {"row", j / a.columns},
                                     {"column", j % a.columns}, {"from", from}, {"text", text}});
                }
            }
            continue;
        }
        // Removing the entire text from one formatted run leaves no fragment.
        const bool erased = b.formats.isEmpty() && a.formats.size() == 1;
        const bool filled = a.formats.isEmpty() && b.formats.size() == 1 &&
                            b.formats.first() == a.defaultFont;
        if (a.formats != b.formats && !erased && !filled)
            return {};
        if (a.pieces == b.pieces)
            continue;
        auto from = a.pieces.join(QString());
        auto text = b.pieces.join(QString());
        if (a.index < 0 || from.contains(QChar::ObjectReplacementCharacter) ||
            text.contains(QChar::ObjectReplacementCharacter) || text.contains(QChar::LineSeparator))
            return {};
        Obj patch{{"op", "patch_text"}, {"paragraph", a.index}, {"from", from}, {"text", text}};
        if (a.pieces.size() > 1) {
            Array fragments;
            for (int j = 0; j < a.pieces.size(); ++j)
                fragments.append(Array{a.pieces.at(j), b.pieces.at(j)});
            patch["fragments"] = fragments;
        }
        edits.append(patch);
    }
    return edits;
}
