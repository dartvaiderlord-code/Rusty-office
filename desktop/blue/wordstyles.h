#pragma once
#include "document.h"

// Resolve defaults and named styles from the package on the worker thread.
// The original style and theme parts remain the authoritative copy on save.
class WordStyles {
    struct Style {
        QString parent;
        Obj font;
        Obj paragraph;
    };
    Style defaults;
    QString normal, majorFont, minorFont;
    QHash<QString, Style> named;
    QHash<QString, QString> colors;
    QHash<QString, QString> hyperlinks;
    double defaultTab = 36.;
    static double twips(const QString &value, bool *ok) {
        double n = value.toDouble(ok);
        if (!*ok && value.size() > 2) {
            static const QMap<QString, double> units{{"pt",1.}, {"in",72.}, {"mm",72./25.4},
                                                     {"cm",72./2.54}, {"pc",12.}, {"pi",12.}};
            const auto unit = value.right(2);
            if (units.contains(unit))
                n = value.chopped(2).toDouble(ok) * units.value(unit) * 20.;
        }
        *ok = *ok && qIsFinite(n);
        return *ok ? qBound(-31680., n, 31680.) / 20. : 0.;
    }
    static QString symbol(QXmlStreamReader &xml) {
        const auto font = attr(xml, "font").toLower();
        bool valid;
        uint code = attr(xml, "char").toUInt(&valid, 16);
        if (!valid || code > 0x10ffff || (code >= 0xd800 && code <= 0xdfff))
            return {};
        const auto b = code >= 0xf000 && code <= 0xf0ff ? code - 0xf000 : code;
        if (font == "symbol") {
            if (b >= 'A' && b <= 'Z') return QString("ΑΒΧΔΕΦΓΗΙϑΚΛΜΝΟΠΘΡΣΤΥςΩΞΨΖ").mid(b-'A',1);
            if (b >= 'a' && b <= 'z') return QString("αβχδεφγηιϕκλμνοπθρστυϖωξψζ").mid(b-'a',1);
            static const QMap<uint, QString> math{{0x22,"∀"},{0x24,"∃"},{0x2d,"−"},{0x40,"≅"},
                {0xa3,"≤"},{0xa5,"∞"},{0xae,"→"},{0xb0,"°"},{0xb1,"±"},{0xb3,"≥"},{0xb4,"×"},
                {0xb7,"•"},{0xb8,"÷"},{0xb9,"≠"},{0xbb,"≈"},{0xd6,"√"},{0xe5,"∑"},{0xf2,"∫"}};
            if (math.contains(b)) return math.value(b);
        } else if (font == "wingdings") {
            static const QMap<uint,QString> signs{{0x6c,"●"},{0x6e,"■"},{0x6f,"□"},{0xa8,"◊"},
                {0xd8,"➢"},{0xe0,"→"},{0xfb,"✗"},{0xfc,"✓"},{0xfd,"☒"},{0xfe,"☑"}};
            if (signs.contains(b)) return signs.value(b);
        }
        if (code < 32 || code == 0x2028 || code == 0x2029 || code == 0xfffc || code == 0xfffe || code == 0xffff)
            return {};
        return QString::fromUcs4(&code, 1);
    }

    void readLinks(const QByteArray &bytes) {
        QXmlStreamReader xml(bytes);
        while (!xml.atEnd()) {
            xml.readNext();
            if (!xml.isStartElement() || xml.name() != "Relationship")
                continue;
            auto attrs = xml.attributes();
            auto type = attrs.value("Type").toString();
            if (attrs.value("TargetMode") != "External" ||
                (type != "http://schemas.openxmlformats.org/officeDocument/2006/relationships/hyperlink" &&
                 type != "http://purl.oclc.org/ooxml/officeDocument/relationships/hyperlink"))
                continue;
            auto target = attrs.value("Target").toString();
            auto id = attrs.value("Id").toString();
            if (!id.isEmpty() && !wordLinkUrl(target).isEmpty())
                hyperlinks.insert(id, target); // Preserve spelling for expected_url.
        }
        if (xml.hasError())
            hyperlinks.clear();
    }

    static void merge(Obj &into, const Obj &fields) {
        for (auto it = fields.begin(); it != fields.end(); ++it) {
            if (it.key() == "tabs" || it.key() == "mark") {
                auto combined = into.value(it.key()).toObject();
                auto values = it.value().toObject();
                for (auto i = values.begin(); i != values.end(); ++i)
                    combined[i.key()] = i.value();
                into[it.key()] = combined;
            } else {
                if (it.key() == "line_spacing") {
                    into.remove("line_pt");
                    into.remove("line_rule");
                }
                if (it.key() == "line_pt")
                    into.remove("line_spacing");
                into[it.key()] = it.value();
            }
        }
    }
    static bool enabled(const QString &value) {
        return value != "0" && value != "false" && value != "off" && value != "none";
    }
    static QString attr(const QXmlStreamReader &reader, const QString &name) {
        return reader.attributes().value(reader.namespaceUri().toString(), name).toString();
    }
    void theme(const QByteArray &bytes) {
        QXmlStreamReader xml(bytes);
        while (!xml.atEnd()) {
            xml.readNext();
            if (!xml.isStartElement())
                continue;
            if (xml.name() == "majorFont" || xml.name() == "minorFont") {
                auto &font = xml.name() == "majorFont" ? majorFont : minorFont;
                while (xml.readNextStartElement()) {
                    if (xml.name() == "latin")
                        font = xml.attributes().value("typeface").toString();
                    xml.skipCurrentElement();
                }
            } else if (xml.name() == "clrScheme") {
                while (xml.readNextStartElement()) {
                    QString role = xml.name().toString();
                    while (xml.readNextStartElement()) {
                        if (xml.name() == "srgbClr")
                            colors[role] = xml.attributes().value("val").toString();
                        else if (xml.name() == "sysClr")
                            colors[role] = xml.attributes().value("lastClr").toString();
                        xml.skipCurrentElement();
                    }
                }
            }
        }
        colors["text1"] = colors.value("dk1");
        colors["text2"] = colors.value("dk2");
        colors["background1"] = colors.value("lt1");
        colors["background2"] = colors.value("lt2");
        colors["hyperlink"] = colors.value("hlink");
        colors["followedHyperlink"] = colors.value("folHlink");
    }
public:
    QString themeColor(QString name) const { return colors.value(name); }
    Obj runProperties(QXmlStreamReader &xml) const {
        Obj result;
        while (xml.readNextStartElement()) {
            const auto key = xml.name().toString();
            const auto value = attr(xml, "val");
            if (key == "b")
                result["bold"] = enabled(value);
            else if (key == "i")
                result["italic"] = enabled(value);
            else if (key == "strike" || key == "dstrike")
                result["strike"] = enabled(value);
            else if (key == "u")
                result["underline"] = enabled(value);
            else if (key == "caps")
                result["all_caps"] = enabled(value);
            else if (key == "smallCaps")
                result["small_caps"] = enabled(value);
            else if (key == "vertAlign")
                result["script"] = value;
            else if (key == "spacing") {
                bool ok = false;
                const auto spacing = twips(value, &ok);
                if (ok && qAbs(spacing) < 100.)
                    result["tracking_pt"] = spacing;
            } else if (key == "highlight")
                result["highlight"] = value;
            else if (key == "rStyle")
                result["ref"] = value;
            else if (key == "color") {
                auto color = value;
                if (color.isEmpty())
                    color = colors.value(attr(xml, "themeColor"));
                result["color"] = color;
            } else if (key == "sz" && value.toInt() > 0)
                result["points"] = qMin(1000, value.toInt()) * .5;
            else if (key == "rFonts") {
                QString font = attr(xml, "ascii");
                if (font.isEmpty())
                    font = attr(xml, "hAnsi");
                auto face = attr(xml, "asciiTheme");
                if (face.isEmpty())
                    face = attr(xml, "hAnsiTheme");
                if ((face == "majorHAnsi" || face == "majorAscii") && !majorFont.isEmpty())
                    font = majorFont;
                if ((face == "minorHAnsi" || face == "minorAscii") && !minorFont.isEmpty())
                    font = minorFont;
                if (!font.isEmpty() && font.size() <= 128)
                    result["family"] = font;
            }
            xml.skipCurrentElement();
        }
        return result;
    }
    double defaultTabPt() const { return defaultTab; }
    Obj paragraphProperties(QXmlStreamReader &xml) const {
        Obj result;
        while (xml.readNextStartElement()) {
            const auto key = xml.name().toString();
            auto value = attr(xml, "val");
            if (key == "rPr") {
                result["mark"] = runProperties(xml);
                continue;
            } else if (key == "contextualSpacing")
                result["contextual"] = enabled(value);
            else if (key == "bidi")
                result["bidi"] = enabled(value);
            else if (key == "sectPr") {
                QString mode = "nextPage";
                while (xml.readNextStartElement()) {
                    if (xml.name() == "type")
                        mode = attr(xml, "val");
                    xml.skipCurrentElement();
                }
                result["section_break"] = mode;
                continue;
            } else if (key == "tabs") {
                Obj tabs;
                while (xml.readNextStartElement()) {
                    bool ok = false;
                    auto pos = twips(attr(xml, "pos"), &ok);
                    if (ok && xml.name() == "tab" && pos >= 0 && tabs.size() < 128)
                        tabs[QString::number(qRound(pos * 20.))] = attr(xml, "val");
                    xml.skipCurrentElement();
                }
                result["tabs"] = tabs;
                continue;
            } else if (key == "pStyle")
                result["style"] = value;
            else if (key == "keepNext")
                result["keep_next"] = enabled(value);
            else if (key == "keepLines")
                result["keep_together"] = enabled(value);
            else if (key == "widowControl")
                result["widow_control"] = enabled(value);
            else if (key == "pageBreakBefore")
                result["page_break_before"] = enabled(value);
            else if (key == "jc") {
                if (value == "start")
                    value = "left";
                else if (value == "end")
                    value = "right";
                else if (value == "both")
                    value = "justify";
                result["align"] = value;
            } else if (key == "numPr") {
                while (xml.readNextStartElement()) {
                    if (xml.name() == "numId")
                        result["list"] = attr(xml, "val");
                    xml.skipCurrentElement();
                }
                continue;
            } else if (key == "spacing" || key == "ind") {
                auto pt = [&](QString name, QString property, double scale = 1.) {
                    bool ok = false;
                    auto n = twips(attr(xml, name), &ok);
                    if (ok)
                        result[property] = n * scale;
                };
                if (key == "ind") {
                    pt("left", "left_pt");
                    pt("right", "right_pt");
                    pt("start", "left_pt");
                    pt("end", "right_pt");
                    pt("firstLine", "first_line_pt");
                    pt("hanging", "first_line_pt", -1);
                } else {
                    pt("before", "before_pt");
                    pt("after", "after_pt");
                    auto mode = attr(xml, "lineRule");
                    const auto line = attr(xml, "line");
                    if (line.toInt() > 0 && (mode.isEmpty() || mode == "auto"))
                        result["line_spacing"] = line.toInt() / 240.;
                    if (mode == "exact" || mode == "atLeast") {
                        bool ok = false;
                        auto height = twips(line, &ok);
                        if (ok && height > 0) {
                            result["line_rule"] = mode;
                            result["line_pt"] = height;
                        }
                    }
                }
            }
            xml.skipCurrentElement();
        }
        return result;
    }
private:
    void inherit(Style &s, QString id) const {
        QVector<QString> chain;
        while (!id.isEmpty() && chain.size() < 32 && named.contains(id) && !chain.contains(id)) {
            chain.append(id);
            id = named.value(id).parent;
        }
        while (!chain.isEmpty()) {
            auto item = named.value(chain.takeLast());
            merge(s.font, item.font);
            merge(s.paragraph, item.paragraph);
        }
    }

public:
    explicit WordStyles(const Package &zip) {
        try {
            QXmlStreamReader xml(zip.part("word/settings.xml", 4 << 20));
            while (!xml.atEnd()) {
                xml.readNext();
                if (xml.isStartElement() && xml.name() == "defaultTabStop") {
                    bool ok = false;
                    auto distance = twips(attr(xml,"val"), &ok);
                    if (ok && distance >= 1)
                        defaultTab = distance;
                    break;
                }
            }
        } catch (const QString &) {
            // The default tab interval is half an inch if no setting is given.
        }
        try {
            readLinks(zip.part("word/_rels/document.xml.rels", 4 << 20));
        } catch (const QString &) {
            // External addresses are metadata only. Never fetch the URL.
        }
        try {
            theme(zip.part("word/theme/theme1.xml", 2 << 20));
        } catch (const QString &) {
            // Theme metadata is optional.
        }
        QByteArray bytes;
        try {
            bytes = zip.part("word/styles.xml", 8 << 20);
        } catch (const QString &) {
            return;
        }
        QXmlStreamReader xml(bytes);
        while (!xml.atEnd()) {
            xml.readNext();
            if (!xml.isStartElement())
                continue;
            if (xml.name() == "docDefaults") {
                while (xml.readNextStartElement()) {
                    while (xml.readNextStartElement()) {
                        if (xml.name() == "pPr")
                            defaults.paragraph = paragraphProperties(xml);
                        else if (xml.name() == "rPr")
                            defaults.font = runProperties(xml);
                        else
                            xml.skipCurrentElement();
                    }
                }
            } else if (xml.name() == "style") {
                auto id = attr(xml, "styleId");
                auto type = attr(xml, "type");
                if ((type != "paragraph" && type != "character") || id.isEmpty() || named.size() >= 8192) {
                    xml.skipCurrentElement();
                    continue;
                }
                auto isDefault = attr(xml, "default");
                if (type == "paragraph" && !isDefault.isEmpty() && enabled(isDefault))
                    normal = id;
                auto &s = named[id];
                while (xml.readNextStartElement()) {
                    if (xml.name() == "pPr")
                        s.paragraph = paragraphProperties(xml);
                    else if (xml.name() == "rPr")
                        s.font = runProperties(xml);
                    else {
                        if (xml.name() == "basedOn")
                            s.parent = attr(xml, "val");
                        xml.skipCurrentElement();
                    }
                }
            }
        }
    }

    // Only use our projection when it exactly matches the core's text.
    // Unknown stories, fields and tracked revisions take the original path.
    template <class Draw>
    Obj read(QXmlStreamReader &xml, const QString &text, Draw draw, bool allowLinks = true, bool cellParagraph = false,
             const Obj &tableFont = {}, const Obj &tableParagraph = {}) const {
        const auto ns = xml.namespaceUri().toString();
        Style base = defaults;
        merge(base.font, tableFont);
        merge(base.paragraph, tableParagraph);
        Obj direct;
        QString plain, target, linkId, linkedText, unlinkedText;
        Array runs, comments, mathOffsets, mathOrder;
        QString projected;
        bool special = false;
        int sequence = 0;
        int note = -1, noteStart = 0;
        bool complexComments = false;
        bool started = false, inRun = false;
        int depth = 1;
        while (depth && !xml.atEnd()) {
            xml.readNext();
            if (xml.isEndElement()) {
                --depth;
                if (xml.namespaceUri() == ns && xml.name() == "r")
                    inRun = false;
                if (depth == 1 && xml.namespaceUri() == ns && xml.name() == "hyperlink")
                    target.clear();
            }
            if (!xml.isStartElement())
                continue;
            ++depth;
            if (xml.name() == "oMath" &&
                (xml.namespaceUri() == "http://schemas.openxmlformats.org/officeDocument/2006/math" ||
                 xml.namespaceUri() == "http://purl.oclc.org/ooxml/officeDocument/math")) {
                mathOffsets.append(plain.size());
                mathOrder.append(double(xml.characterOffset()));
                ++sequence;
                xml.skipCurrentElement();
                --depth;
                continue;
            }
            if (xml.namespaceUri() != ns)
                continue;
            if (allowLinks && depth == 2 &&
                (xml.name() == "commentRangeStart" || xml.name() == "commentRangeEnd")) {
                bool ok = false;
                int id = attr(xml, "id").toInt(&ok);
                if (!ok || id < 0)
                    complexComments = true;
                else if (xml.name() == "commentRangeStart") {
                    if (note >= 0)
                        complexComments = true;
                    note = id;
                    noteStart = plain.size();
                } else {
                    if (id != note || noteStart == plain.size())
                        complexComments = true;
                    else
                        comments.append(Obj{{"id", id}, {"start", noteStart}, {"end", plain.size()}});
                    note = -1;
                }
            } else if (allowLinks && depth == 2 && xml.name() == "hyperlink" &&
                attr(xml, "anchor").isEmpty() && attr(xml, "docLocation").isEmpty()) {
                auto attrs = xml.attributes();
                auto id = attrs.value("http://schemas.openxmlformats.org/officeDocument/2006/relationships",
                                      "id").toString();
                if (id.isEmpty())
                    id = attrs.value("http://purl.oclc.org/ooxml/officeDocument/relationships", "id").toString();
                target = hyperlinks.value(id);
                linkId = QString::number(xml.characterOffset());
            } else if (xml.name() == "pPr" && depth == 2) {
                direct = paragraphProperties(xml);
                --depth;
            } else if (xml.name() == "r") {
                if (!started) {
                    inherit(base, direct.value("style").toString(normal));
                    merge(base.paragraph, direct);
                    started = true;
                }
                direct = {};
                inRun = true;
            } else if (xml.name() == "rPr" && inRun) {
                direct = runProperties(xml);
                --depth;
            } else if (xml.name() == "drawing") {
                draw(xml, plain.size());
                ++sequence;
                --depth;
            } else if (inRun && (xml.name() == "t" || xml.name() == "tab" ||
                                 xml.name() == "br" || xml.name() == "cr" || xml.name() == "sym" ||
                                 xml.name() == "noBreakHyphen" || xml.name() == "softHyphen")) {
                const auto tag = xml.name().toString();
                bool pageBreak = tag == "br" && attr(xml, "type") == "page";
                QString part;
                if (tag == "t")
                    part = xml.readElementText(QXmlStreamReader::SkipChildElements);
                else {
                    if (tag == "noBreakHyphen")
                        part = QChar(0x2011);
                    else if (tag == "softHyphen")
                        part = QChar(0xad);
                    else if (tag == "sym")
                        part = symbol(xml);
                    else
                        part = tag == "tab" ? "\t" : "\n";
                    xml.skipCurrentElement();
                }
                if (tag == "sym" || tag == "noBreakHyphen" || tag == "softHyphen")
                    special = true;
                else
                    projected += part;
                --depth;
                if (part.isEmpty())
                    continue;
                auto style = base;
                auto ref = direct.value("ref").toString();
                if (!ref.isEmpty())
                    inherit(style, ref);
                merge(style.font, direct);
                style.font["text"] = part;
                if (pageBreak)
                    style.font["page_break"] = true;
                if (sequence)
                    style.font["objects_before"] = sequence;
                if (!target.isEmpty()) {
                    style.font["href"] = target;
                    style.font["link_id"] = linkId;
                    linkedText += part;
                } else
                    unlinkedText += part;
                runs.append(style.font);
                plain += part;
            }
        }
        // Some readers expose direct runs and hyperlink labels separately.
        // Keep the XML order only when the ordinary text still agrees.
        if (!cellParagraph && plain != text && (!special || projected != text) && (linkedText.isEmpty() ||
                              (unlinkedText != text && unlinkedText + linkedText != text)))
            return {};
        if (!started) {
            inherit(base, direct.value("style").toString(normal));
            merge(base.paragraph, direct);
        }
        auto mark = base.font;
        merge(mark, base.paragraph.value("mark").toObject());
        if (started && runs.isEmpty())
            merge(mark, direct);
        base.paragraph["mark"] = mark;
        base.paragraph["has_symbols"] = special;
        return {{"runs", runs}, {"format", base.paragraph}, {"text", plain}, {"math_offsets", mathOffsets}, {"math_order", mathOrder},
                {"comments", !complexComments && note < 0 ? comments : Array{}}};
    }

};
