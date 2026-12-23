#include "document.h"
#include "tables.h"

// A table has one source index, while each of its simple cells can be edited
// independently. Keep the original table/row/column address and Qt formats.
// Qt's format indices alone cannot express changes to part of a run.
WordSnapshot::WordSnapshot(QTextDocument *doc) : setup(documentPage(doc)) {
    auto add = [this](QTextBlock block, Block b) {
        b.paragraph = block.blockFormat();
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
            for (int i = 0; i < table->rows(); ++i)
                for (int j = 0; j < table->columns(); ++j) {
                    auto cell = table->cellAt(i, j);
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

bool compare(const Block &a, const Block &b, Array &edits, const Obj &style) {
    if (a.index != b.index || a.row != b.row || a.column != b.column || a.table != b.table ||
        a.list != b.list || a.multiple != b.multiple)
        return false;
    auto expected = a.cell;
    if (!style.isEmpty())
        expected.setBackground(blueTable::rowColor(style, a.row));
    if (expected != b.cell)
        return false;
    if (a.paragraph == b.paragraph && a.formats == b.formats && a.pieces == b.pieces &&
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
                    if (old != now || !a.formats.at(i).isImageFormat() ||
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
    if (a.paragraph != b.paragraph) {
        auto props = changed(paragraphInfo(a.paragraph), paragraphInfo(b.paragraph));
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
    if (setup != next.setup || blocks.size() != next.blocks.size() || tables.size() != next.tables.size())
        return {};
    Array edits;
    QMap<int, Obj> styles;
    for (int i = 0; i < tables.size(); ++i) {
        const auto &before = tables.at(i), &after = next.tables.at(i);
        if (before == after)
            continue;
        auto style = blueTable::style(after);
        int index = before.intProperty(paragraph::Source) - 1;
        // Only permit changes fully explained by a supported table style.
        // Changes to the grid, row count or other properties still fall back.
        if (index < 0 || style.isEmpty() || blueTable::formatted(before, style) != after)
            return {};
        styles.insert(i, style);
        edits.append(blueTable::patch(index, style));
    }
    for (int i = 0; i < blocks.size(); ++i) {
        const auto &a = blocks.at(i), &b = next.blocks.at(i);
        const auto style = styles.value(a.table);
        if (a.formats != b.formats && a.pieces.contains(QString(QChar::ObjectReplacementCharacter))) {
            auto adjusted = b;
            if (!pictureSizes(a, adjusted, edits) || !compare(a, adjusted, edits, style))
                return {};
        } else if (!compare(a, b, edits, style)) {
            return {};
        }
    }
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
