#include "document.h"
#include "paragraphlayout.h"
#include "equation.h"
#include "tableproperties.h"

// A table has one source index, while each of its simple cells can be edited
// independently. Keep the original table/row/column address and Qt formats.
// Qt's format indices alone cannot express changes to part of a run.
WordSnapshot::WordSnapshot(QTextDocument *doc) : setup(documentPage(doc)) {
    auto add = [this](QTextBlock block, Block b) {
        b.paragraph = block.blockFormat();
        b.multiple |= b.paragraph.boolProperty(paragraph::ComplexProjection);
        b.defaultFont = block.charFormat();
        b.links = wordLinks(block);
        b.comments = wordComments(block);
        if (auto list = block.textList())
            b.list = list->formatIndex();
        for (auto f = block.begin(); !f.atEnd(); ++f) {
            auto fragment = f.fragment();
            auto fmt = fragment.charFormat();
            fmt.clearProperty(paragraph::Comment);
            if (!b.formats.isEmpty() && b.formats.last() == fmt)
                b.pieces.last().append(fragment.text());
            else {
                b.pieces.append(fragment.text());
                b.formats.append(fmt);
            }
        }
        blocks.append(std::move(b));
    };
    for (auto it = doc->rootFrame()->begin(); !it.atEnd(); ++it) {
        if (auto table = qobject_cast<QTextTable *>(it.currentFrame())) {
            tables.append(table->format());
            grids.append({table->columns(), table->rows()});
            for (int i = 0; i < table->rows(); ++i)
                for (int j = 0; j < table->columns(); ++j) {
                    auto cell = table->cellAt(i, j);
                    if (cell.row() != i || cell.column() != j)
                        continue;
                    Block b;
                    b.table = tables.size() - 1;
                    b.index = table->format().property(paragraph::Source).toInt() - 1;
                    b.cell = cell.format();
                    b.row = i;
                    b.column = j;
                    auto first = doc->findBlock(cell.firstPosition());
                    b.multiple = first != doc->findBlock(cell.lastPosition());
                    for (auto block = first; block.isValid() && block.position() <= cell.lastPosition();
                         block = block.next())
                        add(block, b);
                }
        } else {
            auto block = it.currentBlock();
            Block b;
            b.index = block.blockFormat().intProperty(paragraph::Source) - 1;
            add(block, b);
        }
    }
}

namespace {
using Block = WordSnapshot::Block;

Obj paragraphInfo(const QTextBlockFormat &fmt) {
    auto align = fmt.alignment();
    QString side = align & Qt::AlignHCenter   ? "center"
                   : align & Qt::AlignRight   ? "right"
                   : align & Qt::AlignJustify ? "justify"
                                              : "left";
    return {{"align", side},
            {"left_pt", fmt.leftMargin() * .75}, {"right_pt", fmt.rightMargin() * .75},
            {"first_line_pt", fmt.textIndent() * .75}, {"before_pt", fmt.topMargin() * .75},
            {"after_pt", fmt.bottomMargin() * .75},
            {"line_spacing", fmt.lineHeightType() == QTextBlockFormat::ProportionalHeight
                                 ? fmt.lineHeight() / 100. : 1.},
            {"keep_together", fmt.boolProperty(paragraph::KeepTogether)},
            {"keep_next", fmt.boolProperty(paragraph::KeepNext)},
            {"widow_control", !fmt.hasProperty(paragraph::WidowControl) ||
                                  fmt.boolProperty(paragraph::WidowControl)}};
}

Obj properties(const QTextCharFormat &fmt) {
    Obj values = fontInfo(fmt);
    // Explicit neutral values turn properties off when a selection is cleared.
    if (!values.contains("color"))
        values["color"] = "auto";
    if (!values.contains("highlight"))
        values["highlight"] = "none";
    if (!values.contains("script"))
        values["script"] = "baseline";
    if (!values.contains("all_caps"))
        values["all_caps"] = false;
    if (!values.contains("small_caps"))
        values["small_caps"] = false;
    return values;
}

Obj changed(const Obj &before, const Obj &after) {
    Obj result;
    for (auto it = after.begin(); it != after.end(); ++it)
        if (it.value() != before.value(it.key()))
            result.insert(it.key(), it.value());
    return result;
}

bool spansFor(const Block &a, const Block &b, bool textChanged, Array &spans) {
    // Match spans on text boundaries, not on Qt run indices. A formatting
    // action can split one original run into several or coalesce neighbours.
    if (a.formats == b.formats && (textChanged || a.pieces == b.pieces))
        return true;
    if (textChanged && a.formats.size() > 1)
        return false;
    int before = 0, after = 0, left = 0, right = 0, offset = 0;
    while (after < b.pieces.size()) {
        const auto &piece = b.pieces.at(after);
        const auto &newStyle = b.formats.at(after);
        int length = piece.size() - right;
        if (!textChanged) {
            if (before >= a.pieces.size())
                return false;
            length = qMin(length, a.pieces.at(before).size() - left);
        }
        const auto &oldStyle = a.formats.isEmpty() ? a.defaultFont : a.formats.at(before);
        if (length <= 0 || piece.at(right).isLowSurrogate() ||
            piece.at(right + length - 1).isHighSurrogate())
            return false;
        if (piece.at(right) == QChar::ObjectReplacementCharacter) {
            if (oldStyle != newStyle)
                return false;
        } else {
            const int end = offset + piece.mid(right, length).toUcs4().size();
            if (oldStyle != newStyle) {
                auto delta = changed(properties(oldStyle), properties(newStyle));
                if (!delta.isEmpty())
                    spans.append(Obj{{"start", offset}, {"end", end}, {"font", delta}});
            }
            offset = end;
        }
        right += length;
        if (right == piece.size()) {
            ++after;
            right = 0;
        }
        left += length;
        if (!textChanged && left == a.pieces.at(before).size()) {
            ++before;
            left = 0;
        }
    }
    return true;
}

// A replacement is identified by its original paragraph and the ordinal
// of the object in that paragraph. Preserve adjacent text and sibling OMML.
bool equationChanges(const Block &before, Block &now, Array &edits) {
    int index = 0, next = 0;
    for (int i = 0; i < before.formats.size(); ++i) {
        const auto &old = before.formats.at(i);
        if (!equations::isEquation(old))
            continue;
        while (next < now.formats.size() && !equations::isEquation(now.formats.at(next)))
            ++next;
        if (next == now.formats.size() || before.pieces.at(i) != now.pieces.at(next))
            return false;
        const auto &piece = before.pieces.at(i);
        const auto &replacement = now.formats.at(next);
        if (old != replacement) {
            if (piece != QString(QChar::ObjectReplacementCharacter) || before.index < 0 ||
                before.row >= 0 || replacement.boolProperty(equations::Limited))
                return false;
            const auto latex = replacement.stringProperty(equations::Source);
            const auto previous = old.stringProperty(equations::MathML);
            if (previous.isEmpty() || latex.isEmpty() ||
                previous == replacement.stringProperty(equations::MathML))
                return false;
            edits.append(Obj{{"op", "patch_equation"}, {"paragraph", before.index},
                             {"index", index}, {"from_mathml", previous}, {"latex", latex}});
            now.formats[next] = old;
        }
        index += piece.count(QChar::ObjectReplacementCharacter);
        ++next;
    }
    for (; next < now.formats.size(); ++next)
        if (equations::isEquation(now.formats.at(next)))
            return false;
    return true;
}

// A resize changes the DrawingML extent, independently of any text
// patches. Locate it by its original text offset, even when text earlier
// in the paragraph has changed. Replacements still require a new package.
bool pictureSizes(const Block &before, Block &now, Array &edits) {
    int pos = 0, next = 0;
    for (int i = 0; i < before.formats.size(); ++i) {
        const auto &old = before.formats.at(i);
        if (!old.isImageFormat()) {
            pos += QString(before.pieces.at(i)).remove(QChar::ObjectReplacementCharacter).toUcs4().size();
            continue;
        }
        while (next < now.formats.size() && !now.formats.at(next).isImageFormat())
            ++next;
        if (next == now.formats.size() || before.pieces.at(i) != now.pieces.at(next))
            return false;
        auto changed = now.formats.at(next).toImageFormat();
        if (old != changed) {
            if (before.index < 0 || before.row >= 0 || before.pieces.at(i).size() != 1)
                return false;
            auto original = old.toImageFormat();
            auto resized = original;
            resized.setWidth(changed.width());
            resized.setHeight(changed.height());
            if (resized != changed)
                return false;
            edits.append(Obj{{"op", "patch_picture_size"}, {"paragraph", before.index},
                             {"offset", pos}, {"from_width_px", original.width()},
                             {"from_height_px", original.height()}, {"width_px", changed.width()},
                             {"height_px", changed.height()}});
            now.formats[next] = original;
        }
        ++next;
    }
    for (; next < now.formats.size(); ++next)
        if (now.formats.at(next).isImageFormat())
            return false;
    return true;
}

// A drag may split a text run or join two equal runs at the old location.
// Normalise these runs for comparison, while retaining the image's resource
// identity, old dimensions and Unicode offset for the package writer.
struct MovedPictures {
    struct Placement {
        QTextImageFormat format;
        int paragraph;
        int offset;
    };
    QMap<QString, Placement> before, after;

    static bool collect(Block &block, QMap<QString, Placement> &placements) {
        if (block.index < 0 || block.row >= 0 || block.list >= 0)
            return false;
        int offset = 0;
        QVector<QTextCharFormat> formats;
        QStringList pieces;
        for (int i = 0; i < block.formats.size(); ++i) {
            const auto &format = block.formats.at(i);
            const auto &piece = block.pieces.at(i);
            if (format.isImageFormat()) {
                auto image = format.toImageFormat();
                if (piece.size() != 1 || placements.contains(image.name()))
                    return false;
                placements.insert(image.name(), {image, block.index, offset});
                continue;
            }
            if (piece.contains(QChar::ObjectReplacementCharacter))
                return false;
            offset += piece.toUcs4().size();
            if (!formats.isEmpty() && formats.last() == format) {
                pieces.last() += piece;
            } else {
                formats.append(format);
                pieces.append(piece);
            }
        }
        block.formats.swap(formats);
        block.pieces.swap(pieces);
        return true;
    }

    bool append(Array &edits) const {
        if (before.size() != after.size())
            return false;
        QSet<QPair<int, int>> destinations;
        for (auto it = before.cbegin(); it != before.cend(); ++it) {
            auto next = after.constFind(it.key());
            if (next == after.cend())
                return false;
            auto place = qMakePair(next->paragraph, next->offset);
            if (destinations.contains(place))
                return false; // relative order at a shared anchor is ambiguous
            destinations.insert(place);
            Obj target{{"paragraph", it->paragraph}, {"offset", it->offset},
                       {"from_width_px", it->format.width()}, {"from_height_px", it->format.height()}};
            if (it->format != next->format) {
                auto adjusted = it->format;
                adjusted.setWidth(next->format.width());
                adjusted.setHeight(next->format.height());
                if (adjusted != next->format)
                    return false;
                auto resize = target;
                resize["op"] = "patch_picture_size";
                resize["width_px"] = adjusted.width();
                resize["height_px"] = adjusted.height();
                edits.append(resize);
            }
            if (it->paragraph != next->paragraph || it->offset != next->offset) {
                target["op"] = "patch_picture_move";
                target["to_paragraph"] = next->paragraph;
                target["to_offset"] = next->offset;
                edits.append(target);
            }
        }
        return true;
    }
};

bool movedInUnchangedText(const Block &a, const Block &b) {
    if (a.pieces == b.pieces)
        return false;
    auto object = QChar::ObjectReplacementCharacter;
    if (!a.pieces.contains(QString(object)) && !b.pieces.contains(QString(object)))
        return false;
    auto old = a.pieces.join(QString()), now = b.pieces.join(QString());
    return old != now && old.remove(object) == now.remove(object);
}

bool compare(const Block &a, const Block &b, Array &edits, const QTextCharFormat &expected) {
    if (a.index != b.index || a.row != b.row || a.column != b.column || a.table != b.table ||
        a.list != b.list || a.multiple != b.multiple)
        return false;
    if (expected != b.cell)
        return false;
    const bool mark = a.pieces.isEmpty() && b.pieces.isEmpty() && a.defaultFont != b.defaultFont;
    if (!mark && a.paragraph == b.paragraph && a.formats == b.formats && a.pieces == b.pieces &&
        a.comments == b.comments)
        return true;
    if (a.index < 0 || a.multiple)
        return false;
    const bool cell = a.row >= 0;
    Obj target = cell ? Obj{{"table", a.index}, {"row", a.row}, {"column", a.column}}
                      : Obj{{"paragraph", a.index}};
    auto from = a.pieces.join(QString());
    auto text = b.pieces.join(QString());
    if (text.contains(QChar::LineSeparator) || from.contains(QChar::LineSeparator))
        return false;
    if (from != text) {
        const bool objects = from.contains(QChar::ObjectReplacementCharacter) ||
                             text.contains(QChar::ObjectReplacementCharacter);
        if (objects && (cell || a.formats != b.formats))
            return false;
        Obj patch = target;
        patch["op"] = cell ? "patch_cell" : "patch_text";
        if (!cell && (a.pieces.size() > 1 || objects)) {
            if (a.formats != b.formats)
                return false;
            Array fragments;
            for (int i = 0; i < a.pieces.size(); ++i) {
                const auto &old = a.pieces.at(i);
                const auto &now = b.pieces.at(i);
                if (old.contains(QChar::ObjectReplacementCharacter) ||
                    now.contains(QChar::ObjectReplacementCharacter)) {
                    // Segment boundaries prevent text crossing a drawing in XML.
                    if (old != now || (!a.formats.at(i).isImageFormat() &&
                                       !equations::isEquation(a.formats.at(i))) ||
                        old.count(QChar::ObjectReplacementCharacter) != old.size())
                        return false;
                    continue;
                }
                fragments.append(Array{old, now});
            }
            if (fragments.isEmpty())
                return false;
            patch["fragments"] = fragments;
        }
        auto before = QString(from).remove(QChar::ObjectReplacementCharacter);
        auto after = QString(text).remove(QChar::ObjectReplacementCharacter);
        if (before == after)
            return false;
        patch["from"] = before;
        patch["text"] = after;
        edits.append(patch);
    }
    Array spans;
    if (!spansFor(a, b, from != text, spans))
        return false;
    Obj options;
    if (!spans.isEmpty())
        options["spans"] = spans;
    if (a.paragraph != b.paragraph || mark) {
        auto props = changed(paragraphInfo(a.paragraph), paragraphInfo(b.paragraph));
        Obj layout;
        if (mark && !cell)
            layout["mark"] = fontInfo(b.defaultFont);
        if (paragraph::line(a.paragraph) != paragraph::line(b.paragraph)) {
            if (!cell) {
                props.remove("line_spacing");
                layout["line"] = paragraph::line(b.paragraph);
            } else if (!paragraph::line(b.paragraph).contains("multiple"))
                return false;
        }
        if (paragraph::tabs(a.paragraph) != paragraph::tabs(b.paragraph)) {
            if (cell)
                return false;
            // Direct removal alone would expose inherited style tabs again.
            QMap<int,Obj> positions;
            for (auto v : paragraph::tabs(a.paragraph)) {
                auto old = v.toObject();
                old["align"] = "clear";
                positions[qRound(old["position_pt"].toDouble()*20.)] = old;
            }
            for (auto v : paragraph::tabs(b.paragraph)) {
                auto tab = v.toObject();
                positions[qRound(tab["position_pt"].toDouble()*20.)] = tab;
            }
            Array stops;
            for (const auto &tab : positions)
                stops.append(tab);
            layout["tabs"] = stops;
        }
        if (!layout.isEmpty())
            edits.append(paragraph::patch(a.index, layout));
        if (!props.isEmpty())
            options["format"] = props;
        auto style = b.paragraph.stringProperty(paragraph::Style);
        if (style != a.paragraph.stringProperty(paragraph::Style))
            options["style"] = style.isEmpty() ? "Normal" : style;
        if (a.paragraph.pageBreakPolicy() != b.paragraph.pageBreakPolicy())
            options["page_break"] = bool(b.paragraph.pageBreakPolicy() & QTextFormat::PageBreak_AlwaysBefore);
        if (a.paragraph.indent() != b.paragraph.indent() ||
            a.paragraph.layoutDirection() != b.paragraph.layoutDirection())
            return false;
    }
    if (!options.isEmpty()) {
        for (auto it = target.begin(); it != target.end(); ++it)
            options.insert(it.key(), it.value());
        options["op"] = cell ? "patch_cell_format" : "patch_format";
        options["from"] = QString(text).remove(QChar::ObjectReplacementCharacter);
        edits.append(options);
    }
    if (!patchComments(a.comments, b.comments, cell ? -1 : a.index, from, text, edits))
        return false;
    // Text edits with matching fragments keep their wrappers in place.
    // Never attempt to infer new hyperlink boundaries after reflowing runs.
    if (from != text && !a.links.isEmpty())
        return a.formats == b.formats;
    return patchLinks(a.links, b.links, cell ? -1 : a.index, text, edits);
}
} // namespace

std::optional<Array> WordSnapshot::changes(const WordSnapshot &next) const {
    if (blocks.size() != next.blocks.size() || tables.size() != next.tables.size() || grids != next.grids)
        return {};
    Array edits, properties;
    if (setup != next.setup) {
        // The page dialog represents an absent counter as an unchecked box.
        // Never send the paper picker's fallback A4 for a custom page size.
        auto before = setup, after = next.setup;
        for (auto page : {&before, &after})
            if (!page->contains("page_numbers"))
                page->insert("page_numbers", false);
        Obj delta;
        for (QString key : {"margins_mm", "orientation", "paper", "custom_mm"}) {
            auto from = before.take(key), to = after.take(key);
            if (from != to) {
                if (to.isUndefined() && ((key == "paper" && next.setup.contains("custom_mm")) ||
                                          (key == "custom_mm" && next.setup.contains("paper"))))
                    continue;
                if (to.isUndefined() || to.isNull())
                    return {};
                delta.insert(key, to);
            }
        }
        // Headers, footers, counters and unrecognized options still need
        // their own edit paths, even when the margins changed as well.
        if (before != after)
            return {};
        if (!delta.isEmpty())
            edits.append(Obj{{"op", "patch_page_setup"}, {"setup", delta}});
    }
    QMap<int, Obj> styles;
    QMap<int, blueTable::Properties> changed;
    for (int i = 0; i < tables.size(); ++i) {
        const auto &before = tables.at(i), &after = next.tables.at(i);
        if (before == after || (setup != next.setup &&
                               blueTable::Properties(before).frame(before, next.setup) == after))
            continue;
        int index = before.intProperty(paragraph::Source) - 1;
        if (index < 0)
            return {};
        auto expected = before;
        auto style = blueTable::style(after);
        bool restyle = blueTable::style(before) != style;
        blueTable::Properties old(before), current(after);
        if (restyle) {
            if (style.isEmpty())
                return {};
            styles.insert(i, style);
            edits.append(blueTable::patch(index, style));
            expected = blueTable::formatted(expected, style);
            old.followStyle(style);
        }
        // Never silently ignore a deleted property when undoing across
        // a save. Only patch edits represented by the writer's protocol.
        if (current.removesProperties(old))
            return {};
        auto delta = current.difference(old, restyle);
        if (!delta.isEmpty())
            properties.append(blueTable::propertiesPatch(index, delta));
        else if (!restyle && current.value() != old.value())
            return {};
        if (current.frame(expected, next.setup) != after)
            return {};
        changed.insert(i, current);
    }
    MovedPictures moved;
    for (int i = 0; i < blocks.size(); ++i) {
        const auto &a = blocks.at(i), &b = next.blocks.at(i);
        auto expected = a.cell;
        if (styles.contains(a.table))
            expected.setBackground(blueTable::rowColor(styles.value(a.table), a.row));
        auto props = changed.constFind(a.table);
        if (props != changed.cend()) {
            auto style = blueTable::style(next.tables.at(a.table));
            auto fallback = blueTable::borderLine(style.value("border").toString("9AACC4"));
            expected = props->cell(expected, a.row, a.column, grids.at(a.table), fallback,
                                   next.tables.at(a.table).borderCollapse());
        }
        if (movedInUnchangedText(a, b)) {
            auto from = a, to = b;
            if (!MovedPictures::collect(from, moved.before) || !MovedPictures::collect(to, moved.after) ||
                !compare(from, to, edits, expected))
                return {};
        } else if (a.formats != b.formats && a.pieces.contains(QString(QChar::ObjectReplacementCharacter))) {
            auto adjusted = b;
            if (!equationChanges(a, adjusted, edits) || !pictureSizes(a, adjusted, edits) ||
                !compare(a, adjusted, edits, expected))
                return {};
        } else if (!compare(a, b, edits, expected)) {
            return {};
        }
    }
    if (!moved.append(edits))
        return {};
    for (auto item : properties)
        edits.append(item);
    return edits;
}

// New documents also use guarded cell patches. This keeps table construction
// independent of run styling, including selections inside one table cell.
void WordDraft::formatCell(const QTextBlock &block, int table, int row, int column) {
    Array spans;
    int offset = 0;
    const auto normal = properties(QTextCharFormat());
    for (auto it = block.begin(); !it.atEnd(); ++it) {
        const auto fragment = it.fragment();
        const int end = offset + fragment.text().toUcs4().size();
        auto font = changed(normal, properties(fragment.charFormat()));
        if (fragment.charFormat().hasProperty(QTextFormat::FontPointSize))
            font["points"] = fragment.charFormat().fontPointSize();
        if (!fragment.charFormat().fontFamily().isEmpty())
            font["family"] = fragment.charFormat().fontFamily();
        if (!font.isEmpty() && offset < end)
            spans.append(Obj{{"start", offset}, {"end", end}, {"font", font}});
        offset = end;
    }
    const auto format = changed(paragraphInfo(QTextBlockFormat()), paragraphInfo(block.blockFormat()));
    if (format.isEmpty() && spans.isEmpty())
        return;
    Obj patch{{"op", "patch_cell_format"}, {"table", table}, {"row", row}, {"column", column},
              {"from", block.text()}, {"spans", spans}};
    if (!format.isEmpty())
        patch["format"] = format;
    cellFormats.append(patch);
}
