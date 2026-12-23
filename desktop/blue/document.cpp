#include "document.h"
#include "paragraphlayout.h"
#include "tableimport.h"
#include "equation.h"
#include "wordstyles.h"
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
    QTextCursor action(document);
    action.beginEditBlock();
    root->setFrameFormat(frame);
    blueTable::reflow(document);
    action.endEditBlock();
}
static Obj sectionPage(const Obj &section) {
    double width = section["width_mm"].toDouble(210);
    double height = section["height_mm"].toDouble(297);
    if (!section["width_mm"].isDouble() && section["orientation"] == "landscape")
        qSwap(width, height);
    Obj setup{{"orientation", width > height ? "landscape" : "portrait"}};
    for (QString name : {"a3", "a4", "a5", "letter", "legal"}) {
        auto size = paperSize({{"paper", name}, {"orientation", setup.value("orientation")}});
        if (qAbs(width - size.width()) < 1 && qAbs(height - size.height()) < 1)
            setup["paper"] = name;
    }
    if (!setup.contains("paper")) {
        if (qMin(width, height) >= 10. && qMax(width, height) <= 558.8)
            setup["custom_mm"] = Obj{{"width", qMin(width, height)}, {"height", qMax(width, height)}};
        else
            setup["paper"] = "a4";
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
    return loadPictureBytes(std::move(bytes));
}

QImage loadPictureBytes(QByteArray bytes) {
    if (bytes.size() > (8 << 20))
        throw QString("Допустимый размер PNG или JPEG — до 8 МиБ.");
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

WordData readWord(Engine &engine, const QString &path, bool asTemplate) {
    WordData data;
    data.info = engine.open(path, "docx", asTemplate);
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
    const WordStyles styles(zip);
    data.info["tab_pt"] = styles.defaultTabPt();
    int count = data.info["paragraphs"].toInt(), p = 0, t = 0;
    Array tableStyles, tableProperties;
    std::optional<blueTable::Reader> tables;
    if (data.info["tables"].toInt() > 0) {
        tables.emplace(zip, styles, [&](QXmlStreamReader &xml, int at, Array &placements) {
            pictures.read(xml, at, placements);
        });
        try {
            tableStyles = engine.request({{"op", "table_styles"}}).toArray();
        } catch (const QString &) {
            // Complex / large packages may exceed the patch reader's limits.
            // Keep the cell properties from the streaming reader in that case.
        }
        try {
            tableProperties = engine.request({{"op", "table_properties"}}).toArray();
        } catch (const QString &) {
            // An unsupported table layout must not prevent opening the document.
        }
    }
    Array paragraphs;
    QXmlStreamReader stream(zip.part("word/document.xml", 64 << 20));
    while (!stream.atEnd()) {
        stream.readNext();
        if (!stream.isStartElement())
            continue;
        if (stream.name() == "tbl") {
            auto rows = engine.request({{"op", "table"}, {"index", t++}});
            if (!tables)
                throw QString("Не удалось сопоставить таблицу с документом.");
            auto table = tables->read(stream, rows.toArray(), tableStyles.at(t - 1).toObject(),
                                      tableProperties.at(t - 1).toObject());
            if (!table.isEmpty()) {
                table["source_index"] = t;
                data.blocks.append(table);
            }
        } else if (stream.name() == "p" && p < count) {
            if (p % 10000 == 0)
                paragraphs = engine.request({{"op", "paragraphs"}, {"start", p}, {"count", 10000}}).toArray();
            auto para = paragraphs.at(p++ % 10000).toObject();
            Array placements;
            auto layout = styles.read(stream, para["text"].toString(), [&](QXmlStreamReader &xml, int at) {
                const auto order = double(xml.characterOffset());
                const auto before = placements.size();
                pictures.read(xml, at, placements);
                if (placements.size() > before) {
                    auto picture = placements.last().toObject();
                    picture["order"] = order;
                    placements[before] = picture;
                }
            });
            if (!layout.isEmpty()) {
                auto props = layout["format"].toObject();
                auto format = para["format"].toObject();
                for (auto it = props.begin(); it != props.end(); ++it)
                    format.insert(it.key(), it.value());
                para["format"] = format;
                if (props.contains("align"))
                    para["alignment"] = props.value("align");
                if (props.contains("page_break_before"))
                    para["page_break_before"] = props.value("page_break_before");
                if (props.contains("list") && props["list"] != "0")
                    para["numbered"] = lists.value(props.value("list").toString());
                auto equations = para["equations"].toArray();
                const auto offsets = layout["math_offsets"].toArray();
                if (equations.size() == offsets.size()) {
                    for (int i = 0; i < equations.size(); ++i) {
                        auto equation = equations.at(i).toObject();
                        equation["offset_utf16"] = offsets.at(i);
                        equation["order"] = layout["math_order"].toArray().at(i);
                        equations[i] = equation;
                    }
                    if (!equations.isEmpty() && layout["text"].toString().trimmed().isEmpty() &&
                        placements.isEmpty() && !props.contains("align")) {
                        auto alignment = equations.first().toObject()["display_alignment"].toString();
                        for (const auto &item : equations)
                            if (item.toObject()["display_alignment"].toString() != alignment)
                                alignment.clear();
                        if (!alignment.isEmpty())
                            para["alignment"] = alignment;
                    }
                    para["equations"] = equations;
                    para["layout_objects"] = true;
                    para["text"] = layout.value("text");
                    para["runs"] = layout.value("runs");
                    para["comments"] = layout.value("comments");
                    if (!placements.isEmpty())
                        para["pictures"] = placements;
                }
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

const QMap<QString, QColor> &wordHighlights() {
    static const QMap<QString, QColor> palette{
        {"black", "#000000"}, {"blue", "#0000ff"}, {"cyan", "#00ffff"}, {"green", "#00ff00"},
        {"magenta", "#ff00ff"}, {"red", "#ff0000"}, {"yellow", "#ffff00"}, {"white", "#ffffff"},
        {"darkBlue", "#000080"}, {"darkCyan", "#008080"}, {"darkGreen", "#008000"},
        {"darkMagenta", "#800080"}, {"darkRed", "#800000"}, {"darkYellow", "#808000"},
        {"darkGray", "#808080"}, {"lightGray", "#c0c0c0"}};
    return palette;
}

QTextCharFormat character(Obj run) {
    QTextCharFormat f;
    if (!run.value("href").toString().isEmpty()) {
        f.setAnchor(true);
        f.setAnchorHref(run.value("href").toString());
        f.setProperty(paragraph::LinkId, run.value("link_id").toString());
    }
    if (run["family"].isString())
        f.setFontFamily(run["family"].toString());
    if (run["points"].isDouble())
        f.setFontPointSize(qBound(1., run["points"].toDouble(), 500.));
    if (run["tracking_pt"].isDouble()) {
        f.setFontLetterSpacingType(QFont::AbsoluteSpacing);
        f.setFontLetterSpacing(run["tracking_pt"].toDouble() / .75);
    }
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
    const auto highlight = wordHighlights().value(run["highlight"].toString());
    if (highlight.isValid())
        f.setBackground(highlight);
    return f;
}

QTextImageFormat wordPicture(const Obj &placement) {
    QTextImageFormat shape;
    shape.setName(imageName(placement["index"].toInt()));
    shape.setWidth(placement["width"].toDouble());
    shape.setHeight(placement["height"].toDouble());
    return shape;
}

void displayWord(QTextDocument *doc, const WordData &data) {
    doc->setUndoRedoEnabled(false);
    doc->clear();
    auto options = doc->defaultTextOption();
    options.setTabStopDistance(data.info["tab_pt"].toDouble(36.) / .75);
    doc->setDefaultTextOption(options);
    auto page = data.info.contains("page") ? data.info["page"].toObject() : sectionPage({});
    for (QString key : {"header", "footer"})
        page[key] = data.info.value(key).toString();
    setDocumentPage(doc, page);
    for (int i = 0; i < data.images.size(); ++i)
        doc->addResource(QTextDocument::ImageResource, QUrl(imageName(i)), data.images.at(i));
    QTextCursor c(doc);
    QMap<int, Obj> notes;
    for (auto item : data.info["comment_entries"].toArray()) {
        const auto note = item.toObject();
        notes.insert(note.value("id").toInt(-1), note);
    }
    bool next = false;
    int tableIndex = 0;
    QTextList *list = nullptr;
    bool previousBreak = false;
    for (int bi = 0; bi < data.blocks.size(); ++bi) {
        const auto block = data.blocks.at(bi).toObject();
        if (block.contains("table")) {
            auto table = block;
            // Qt suppresses adjacent paragraph spacing at a table boundary.
            // Retain the requested gaps on the corresponding frame edges.
            if (bi > 0) {
                auto above = data.blocks.at(bi - 1).toObject().value("format").toObject();
                table["above_pt"] = above.value("after_pt");
            }
            if (bi + 1 < data.blocks.size()) {
                auto below = data.blocks.at(bi + 1).toObject().value("format").toObject();
                table["below_pt"] = below.value("before_pt");
            }
            ++tableIndex;
            blueTable::insert(c, table, block.value("source_index").toInt(tableIndex));
            previousBreak = false;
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
        auto sameStyle = [&](int pos) {
            if (pos < 0 || pos >= data.blocks.size())
                return false;
            const auto other = data.blocks.at(pos).toObject();
            return !other.contains("table") && other.value("style") == block.value("style");
        };
        const bool contextual = format["contextual"].toBool();
        fmt.setBottomMargin(contextual && sameStyle(bi + 1) ? 0 : format["after_pt"].toDouble() / .75);
        fmt.setTopMargin(contextual && sameStyle(bi - 1) ? 0 : format["before_pt"].toDouble() / .75);
        if (format["bidi"].toBool())
            fmt.setLayoutDirection(Qt::RightToLeft);
        const auto tabs = format["tabs"].toObject();
        QMap<int, QTextOption::Tab> stops;
        for (auto it = tabs.begin(); it != tabs.end(); ++it) {
            const auto kind = it.value().toString();
            if (kind == "clear" || kind == "bar" || kind == "num")
                continue;
            const int pos = it.key().toInt();
            QTextOption::Tab tab;
            tab.position = pos / 15.;
            if (kind == "right" || kind == "end")
                tab.type = QTextOption::RightTab;
            else if (kind == "center")
                tab.type = QTextOption::CenterTab;
            else if (kind == "decimal") {
                tab.type = QTextOption::DelimiterTab;
                tab.delimiter = block["text"].toString().contains(',') ? ',' : '.';
            } else
                tab.type = QTextOption::LeftTab;
            stops[pos] = tab;
        }
        if (!stops.isEmpty())
            fmt.setTabPositions(stops.values());
        fmt.setTextIndent(format["first_line_pt"].toDouble() * 4 / 3);
        fmt.setLeftMargin(format["left_pt"].toDouble() * 4 / 3);
        fmt.setRightMargin(format["right_pt"].toDouble() * 4 / 3);
        auto align = block["alignment"].toString();
        if (align == "center")
            fmt.setAlignment(Qt::AlignHCenter);
        if (align == "right")
            fmt.setAlignment(Qt::AlignRight);
        if (align == "justify")
            fmt.setAlignment(Qt::AlignJustify);
        const auto mark = character(format["mark"].toObject());
        const auto runs = block["runs"].toArray();
        const auto math = block["equations"].toArray();
        const auto pictures = block["pictures"].toArray();
        const auto text = block["text"].toString();
        const auto last = runs.isEmpty() ? Obj{} : runs.last().toObject();
        const auto section = format["section_break"].toString();
        bool endsWithBreak = last["page_break"].toBool();
        if (endsWithBreak && ((!pictures.isEmpty() && pictures.last().toObject()["offset"].toInt() >= text.size()) ||
                              (!math.isEmpty() && math.last().toObject()["offset_utf16"].toInt() >= text.size())))
            endsWithBreak = false;
        const bool follows = bi + 1 < data.blocks.size();
        const bool before = block["page_break_before"].toBool() || previousBreak;
        previousBreak = follows && (endsWithBreak || section == "nextPage" || section == "oddPage" || section == "evenPage");
        if (before && bi > 0)
            fmt.setPageBreakPolicy(QTextFormat::PageBreak_AlwaysBefore);
        if (previousBreak && data.blocks.at(bi + 1).toObject().contains("table"))
            fmt.setPageBreakPolicy(fmt.pageBreakPolicy() | QTextFormat::PageBreak_AlwaysAfter);
        if (format["has_symbols"].toBool() || text.contains('\n'))
            fmt.setProperty(paragraph::ComplexProjection, true);
        const auto height = format["line_pt"].toDouble();
        if (height > 0)
            fmt.setLineHeight(height / .75, format["line_rule"] == "exact" ?
                              QTextBlockFormat::FixedHeight : QTextBlockFormat::MinimumHeight);
        else
            fmt.setLineHeight(qBound(10., format["line_spacing"].toDouble(1.) * 100., 10000.),
                              QTextBlockFormat::ProportionalHeight);
        if (next)
            c.insertBlock(fmt, mark);
        else {
            c.setBlockFormat(fmt);
            c.setBlockCharFormat(mark);
        }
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
        int inserted = 0, m = 0, offset = 0;
        // A tab, soft break or hard break each occupies one UTF-16 position.
        // Pictures and equations occupy no text positions in the source XML.
        auto inlineObjects = [&](int run) {
            for (;;) {
                const auto f = m < math.size() ? math.at(m).toObject() : Obj{};
                const auto p = inserted < pictures.size() ? pictures.at(inserted).toObject() : Obj{};
                const bool formula = m < math.size() && (block["layout_objects"].toBool()
                    ? f["offset_utf16"].toInt() <= offset : f["before_run"].toInt() <= run);
                const bool image = inserted < pictures.size() && p["offset"].toInt() <= offset;
                if (!formula && !image)
                    break;
                if (formula && (!image || f["order"].toDouble() < p["order"].toDouble())) {
                    equations::insert(c, f);
                    ++m;
                } else {
                    c.insertImage(wordPicture(p));
                    ++inserted;
                }
            }
        };
        QString joined;
        for (auto item : runs)
            joined += item.toObject()["text"].toString();
        if (math.isEmpty() && joined != text)
            c.insertText(QString(text).replace('\n', QChar::LineSeparator), mark);
        else {
            for (int i = 0; i < runs.size(); ++i) {
                inlineObjects(i);
                const auto run = runs.at(i).toObject();
                auto part = run["text"].toString();
                if (run["page_break"].toBool()) {
                    if (i + 1 != runs.size() || !endsWithBreak || !follows) {
                        auto continuation = fmt;
                        continuation.setPageBreakPolicy(QTextFormat::PageBreak_AlwaysBefore);
                        if (c.atBlockStart() && !(c.blockFormat().pageBreakPolicy() & QTextFormat::PageBreak_AlwaysBefore)
                            && bi > 0)
                            c.setBlockFormat(continuation);
                        else {
                            continuation.setTextIndent(0);
                            continuation.setTopMargin(0);
                            c.insertBlock(continuation, mark);
                        }
                    }
                } else
                    c.insertText(part.replace('\n', QChar::LineSeparator), character(run));
                offset += part.size();
            }
            inlineObjects(runs.size());
        }
        if (!inserted && !m && c.block().position() == start && c.block().text() == text) {
            for (auto item : block.value("comments").toArray()) {
                const auto range = item.toObject();
                auto note = notes.value(range["id"].toInt(-1));
                if (note.isEmpty())
                    continue;
                auto anchor = c;
                anchor.setPosition(start + range["start"].toInt());
                anchor.setPosition(start + range["end"].toInt(), QTextCursor::KeepAnchor);
                QTextCharFormat annotation;
                annotation.setProperty(paragraph::Comment, note);
                anchor.mergeCharFormat(annotation);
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
    if (fmt.fontCapitalization() == QFont::AllUppercase)
        font["all_caps"] = true;
    if (fmt.fontCapitalization() == QFont::SmallCaps)
        font["small_caps"] = true;
    if (fmt.background().style() != Qt::NoBrush) {
        const auto name = wordHighlights().key(fmt.background().color());
        if (!name.isEmpty())
            font["highlight"] = name;
    }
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
    int index = 0, tableIndex = 0;
    auto root = doc->rootFrame();
    for (auto it = root->begin(); !it.atEnd(); ++it) {
        if (auto table = qobject_cast<QTextTable *>(it.currentFrame())) {
            Array rows;
            for (int i = 0; i < table->rows(); ++i) {
                Array cells;
                for (int j = 0; j < table->columns(); ++j) {
                    auto cell = table->cellAt(i, j);
                    if (cell.row() != i || cell.column() != j) {
                        cells.append(QString());
                        continue;
                    }
                    auto range = cell.firstCursorPosition();
                    range.setPosition(cell.lastPosition(), QTextCursor::KeepAnchor);
                    if (range.selectedText().contains(QChar::ObjectReplacementCharacter))
                        throw QString("Перенесите рисунки и уравнения за пределы таблицы перед сохранением.");
                    const auto text = range.selectedText();
                    if (!text.contains(QChar::ParagraphSeparator) && !text.contains(QChar::LineSeparator))
                        draft.formatCell(cell.firstCursorPosition().block(), tableIndex, i, j);
                    cells.append(QString(text).replace(QChar::ParagraphSeparator, '\n'));
                }
                rows.append(cells);
            }
            edits.append(Obj{{"op", "table"}, {"rows", rows}});
            auto style = blueTable::style(table->format());
            if (!style.isEmpty())
                draft.cellFormats.append(blueTable::patch(tableIndex, style));
            auto properties = blueTable::Properties(table->format()).value();
            if (!properties.isEmpty())
                draft.cellFormats.append(blueTable::propertiesPatch(tableIndex, properties));
            ++tableIndex;
            continue;
        }
        auto block = it.currentBlock();
        if (!patchComments({}, wordComments(block), index, block.text(), block.text(), draft.comments))
            throw QString("У примечания должен быть один непрерывный фрагмент обычного текста.");
        if (!patchLinks({}, wordLinks(block), index, block.text(), draft.links))
            throw QString("Разместите ссылки в обычных абзацах без рисунков и уравнений.");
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
                        QSize(qMax(1, qRound(image.width())), qMax(1, qRound(image.height()))), pixels, frag.position() + n});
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
        Obj layout;
        if (fmt.lineHeightType() == QTextBlockFormat::FixedHeight ||
            fmt.lineHeightType() == QTextBlockFormat::MinimumHeight)
            layout["line"] = paragraph::line(fmt);
        if (!fmt.tabPositions().isEmpty())
            layout["tabs"] = paragraph::tabs(fmt);
        if (block.text().isEmpty() && block.charFormat().fontPointSize() > 0)
            layout["mark"] = fontInfo(block.charFormat());
        if (!layout.isEmpty())
            draft.cellFormats.append(paragraph::patch(index, layout));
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
