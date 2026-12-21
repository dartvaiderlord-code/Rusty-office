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
        for (auto it = fields.begin(); it != fields.end(); ++it)
            into[it.key()] = it.value();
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
            else if (key == "highlight")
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
                if (font.isEmpty())
                    font = face == "majorHAnsi" ? majorFont : face == "minorHAnsi" ? minorFont : QString();
                if (!font.isEmpty() && font.size() <= 128)
                    result["family"] = font;
            }
            xml.skipCurrentElement();
        }
        return result;
    }
    static Obj paragraphProperties(QXmlStreamReader &xml) {
        Obj result;
        while (xml.readNextStartElement()) {
            const auto key = xml.name().toString();
            auto value = attr(xml, "val");
            if (key == "pStyle")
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
                    auto n = attr(xml, name).toInt(&ok);
                    if (ok)
                        result[property] = qBound(-31680, n, 31680) * scale / 20.;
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
                    auto line = attr(xml, "line").toInt();
                    if (line > 0 && (mode.isEmpty() || mode == "auto"))
                        result["line_spacing"] = line / 240.;
                }
            }
            xml.skipCurrentElement();
        }
        return result;
    }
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
    Obj read(QXmlStreamReader &xml, const QString &text, Draw draw, bool allowLinks = true) const {
        const auto ns = xml.namespaceUri().toString();
        Style base = defaults;
        Obj direct;
        QString plain, target, linkId, linkedText, unlinkedText;
        Array runs, comments;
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
                --depth;
            } else if (inRun && (xml.name() == "t" || xml.name() == "tab" ||
                                 xml.name() == "br" || xml.name() == "cr")) {
                QString part;
                if (xml.name() == "t")
                    part = xml.readElementText(QXmlStreamReader::SkipChildElements);
                else {
                    part = xml.name() == "tab" ? "\t" : "\n";
                    xml.skipCurrentElement();
                }
                --depth;
                if (part.isEmpty())
                    continue;
                auto style = base;
                auto ref = direct.value("ref").toString();
                if (!ref.isEmpty())
                    inherit(style, ref);
                merge(style.font, direct);
                style.font["text"] = part;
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
        if (plain != text && (linkedText.isEmpty() ||
                              (unlinkedText != text && unlinkedText + linkedText != text)))
            return {};
        if (!started) {
            inherit(base, direct.value("style").toString(normal));
            merge(base.paragraph, direct);
        }
        return {{"runs", runs}, {"format", base.paragraph}, {"text", plain},
                {"comments", !complexComments && note < 0 ? comments : Array{}}};
    }

    Array table(QXmlStreamReader &xml, const Array &rows) const {
        Array result;
        while (xml.readNextStartElement()) {
            if (xml.name() != "tr" || result.size() >= rows.size()) {
                xml.skipCurrentElement();
                continue;
            }
            Array row;
            auto texts = rows.at(result.size()).toArray();
            while (xml.readNextStartElement()) {
                if (xml.name() != "tc" || row.size() >= texts.size()) {
                    xml.skipCurrentElement();
                    continue;
                }
                Obj details;
                int paragraphs = 0;
                QString fill;
                while (xml.readNextStartElement()) {
                    if (xml.name() == "tcPr") {
                        while (xml.readNextStartElement()) {
                            if (xml.name() == "shd")
                                fill = attr(xml, "fill");
                            xml.skipCurrentElement();
                        }
                    } else if (xml.name() == "p" && ++paragraphs == 1) {
                        details = read(xml, texts.at(row.size()).toString(),
                                       [](QXmlStreamReader &s, int) { s.skipCurrentElement(); }, false);
                    } else
                        xml.skipCurrentElement();
                }
                if (paragraphs != 1)
                    details = {};
                if (fill.size() == 6)
                    details["fill"] = fill;
                row.append(details);
            }
            result.append(row);
        }
        return result;
    }
};
