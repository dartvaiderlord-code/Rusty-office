#include "tableproperties.h"
#include "office.h"

#include <limits>
#include <numeric>

namespace blueTable {
namespace {
constexpr int Property = QTextFormat::UserProperty + 73;

Obj merge(Obj first, const Obj &second) {
    for (auto it = second.begin(); it != second.end(); ++it)
        first[it.key()] = it.value();
    return first;
}

Array resized(Array values, int n) {
    while (values.size() < n)
        values.append(QJsonValue::Null);
    while (values.size() > n)
        values.removeLast();
    return values;
}

Obj delta(const Obj &before, const Obj &after) {
    Obj result;
    for (auto it = after.begin(); it != after.end(); ++it) {
        const auto key = it.key();
        const auto old = before.value(key);
        if (old == it.value())
            continue;
        if (key == "borders" || key == "padding_cm") {
            auto changes = delta(old.toObject(), it.value().toObject());
            if (!changes.isEmpty())
                result[key] = changes;
        } else {
            result[key] = it.value();
        }
    }
    return result;
}

QTextFrameFormat::BorderStyle kind(const QString &name) {
    if (name == "none")
        return QTextFrameFormat::BorderStyle_None;
    if (name == "dashed")
        return QTextFrameFormat::BorderStyle_Dashed;
    if (name == "dotted")
        return QTextFrameFormat::BorderStyle_Dotted;
    if (name == "double")
        return QTextFrameFormat::BorderStyle_Double;
    return QTextFrameFormat::BorderStyle_Solid;
}

void side(QTextTableCellFormat &format, const QString &edge, const Obj &line) {
    if (line.isEmpty())
        return;
    auto style = kind(line["style"].toString());
    auto brush = QBrush(QColor("#" + line["color"].toString("9AACC4")));
    // A double border needs room for two strokes and the gap in Qt 5.
    double minimum = style == QTextFrameFormat::BorderStyle_Double ? 3. : 1.;
    auto width = style == QTextFrameFormat::BorderStyle_None ? 0. : qMax(minimum, line["width_pt"].toDouble(.75) / .75);
    if (edge == "top") {
        format.setTopBorder(width);
        format.setTopBorderStyle(style);
        format.setTopBorderBrush(brush);
    } else if (edge == "bottom") {
        format.setBottomBorder(width);
        format.setBottomBorderStyle(style);
        format.setBottomBorderBrush(brush);
    } else if (edge == "left") {
        format.setLeftBorder(width);
        format.setLeftBorderStyle(style);
        format.setLeftBorderBrush(brush);
    } else {
        format.setRightBorder(width);
        format.setRightBorderStyle(style);
        format.setRightBorderBrush(brush);
    }
}
} // namespace

Properties::Properties(Obj value) {
    const auto list = value.take("cells").toArray();
    root = value;
    for (const auto &entry : list) {
        auto props = entry.toObject();
        int r = props.take("row").toInt(-1);
        int c = props.take("column").toInt(-1);
        if (r >= 0 && c >= 0 && !props.isEmpty())
            cells.insert({r, c}, props);
    }
}

Properties::Properties(const QTextTableFormat &format) : Properties(format.property(Property).toJsonObject()) {
    inheritedFills = format.property(Layout).toJsonObject().value("inherited_fills").toArray();
}

Obj Properties::value() const {
    Obj result = root;
    Array list;
    for (auto it = cells.begin(); it != cells.end(); ++it) {
        auto cell = it.value();
        if (cell.isEmpty())
            continue;
        cell["row"] = it.key().first;
        cell["column"] = it.key().second;
        list.append(cell);
    }
    if (!list.isEmpty())
        result["cells"] = list;
    return result;
}

bool Properties::removesProperties(const Properties &before) const {
    // Drop back to the explicit copy path when undo removed a key.
    // The writer only receives changed values and cannot delete a key by omission.
    auto missing = [](const Obj &old, const Obj &current) {
        for (auto it = old.begin(); it != old.end(); ++it) {
            if (!current.contains(it.key()))
                return true;
            if (it.key() == "padding_cm" || it.key() == "borders") {
                auto parts = current.value(it.key()).toObject();
                for (const auto &key : it.value().toObject().keys())
                    if (!parts.contains(key))
                        return true;
            }
        }
        return false;
    };
    if (missing(before.root, root))
        return true;
    for (auto it = before.cells.begin(); it != before.cells.end(); ++it)
        if (missing(it.value(), cells.value(it.key())))
            return true;
    return false;
}

Obj Properties::difference(const Properties &before, bool restyle) const {
    Properties result;
    result.root = delta(before.root, root);
    // The Rust writer understands null placeholders for unaffected grid
    // columns and rows. Keep original twips and unsupported row rules there.
    auto changed = [&](QString key) {
        auto data = root.value(key).toArray();
        auto old = before.root.value(key).toArray();
        for (int i = 0; i < data.size(); ++i)
            if (data.at(i) == old.at(i))
                data[i] = QJsonValue::Null;
        result.root[key] = data;
    };
    if (result.root.contains("widths_cm"))
        changed("widths_cm");
    if (result.root.contains("heights_cm") || result.root.contains("height_rules")) {
        auto heights = root["heights_cm"].toArray();
        auto rules = root["height_rules"].toArray();
        auto oldHeights = before.root["heights_cm"].toArray(), oldRules = before.root["height_rules"].toArray();
        for (int i = 0; i < heights.size(); ++i) {
            if (heights.at(i) == oldHeights.at(i) && rules.at(i) == oldRules.at(i)) {
                heights[i] = QJsonValue::Null;
                if (i < rules.size())
                    rules[i] = QJsonValue::Null;
            }
        }
        result.root["heights_cm"] = heights;
        if (!rules.isEmpty())
            result.root["height_rules"] = rules;
    }
    for (auto it = cells.begin(); it != cells.end(); ++it) {
        auto changes = delta(before.cells.value(it.key()), it.value());
        // Grid width edits also update tcW. Restore any per-cell preference
        // in those columns, even when its own value did not change.
        if (it.value().contains("width_cm") &&
            result.root.value("widths_cm").toArray().at(it.key().second).isDouble())
            changes["width_cm"] = it.value().value("width_cm");
        if (restyle) {
            for (auto key : {"fill", "borders"})
                if (it.value().contains(key))
                    changes[key] = it.value().value(key);
        }
        if (!changes.isEmpty())
            result.cells[it.key()] = changes;
    }
    return result.value();
}

Obj borderLine(QString color) {
    if (color == "none")
        return {{"style", "none"}};
    return {{"style", "single"}, {"color", color}, {"width_pt", .75}};
}

void Properties::followStyle(const Obj &style) {
    // A replacement style supersedes inherited shading. Respect any fill
    // the user explicitly changed since opening this document.
    for (auto entry : inheritedFills) {
        const auto values = entry.toArray();
        auto it = cells.find({values.at(0).toInt(), values.at(1).toInt()});
        if (it != cells.end() && it.value().value("fill") == values.at(2)) {
            it.value().remove("fill");
            if (it.value().isEmpty())
                cells.erase(it);
        }
    }
    inheritedFills = {};
    if (root.contains("header"))
        root["header"] = style["header"];
    if (root.contains("borders")) {
        Obj borders;
        for (const auto &edge : edges)
            borders[edge] = borderLine(style["border"].toString());
        root["borders"] = borders;
    }
}

QTextTableFormat Properties::frame(QTextTableFormat format, const Obj &page) const {
    auto data = value();
    if (data.isEmpty())
        return format;
    auto layout = format.property(Layout).toJsonObject();
    const auto previous = format.property(Property).toJsonObject();
    const bool imported = !layout.isEmpty();
    if (imported && !previous.isEmpty()) {
        // Keep preferred Word widths through unrelated edits, but let a
        // new width or an explicit AutoFit command replace that preference.
        if (previous.value("widths_cm") != root.value("widths_cm") ||
            previous.value("autofit") != root.value("autofit")) {
            layout.remove("width_cm");
            layout.remove("percent");
            layout["use_grid"] = false;
        }
        if (previous.value("header") != root.value("header"))
            layout.remove("headers");
        format.setProperty(Layout, layout);
    }
    format.setProperty(Property, data);
    if (root.contains("align")) {
        auto align = root["align"].toString();
        format.setAlignment(align == "center" ? Qt::AlignHCenter : align == "right" ? Qt::AlignRight : Qt::AlignLeft);
        if (imported) {
            double indent = align == "left" ? layout.value("tblInd").toDouble() : 0.;
            format.setLeftMargin(indent * pixelsPerCm);
            const auto spacing = layout.value("tblCellSpacing").toDouble() * pixelsPerCm;
            format.setCellSpacing(spacing);
            format.setBorderCollapse(spacing == 0.);
        }
    }
    if (root.contains("header"))
        format.setHeaderRowCount(root["header"].toBool() ? qMax(1, layout.value("headers").toInt()) : 0);
    // tblLayout=autofit still has a preferred grid in Word. VariableLength
    // alone collapses a wide table containing short labels to just the text.
    const bool useGrid = imported && layout.value("use_grid").toBool(true);
    const auto margins = page.value("margins_mm").toObject();
    double right = margins.value("right").toDouble(20.) * pixelsPerCm / 10.;
    double available = qMax(1., qRound(paperSize(page).width() * pixelsPerCm / 10.) -
                                   margins.value("left").toDouble(20.) * pixelsPerCm / 10. - right - 2.);
    const bool centered = format.alignment() & Qt::AlignHCenter;
    const bool trailing = format.alignment() & Qt::AlignRight;
    if (!imported || centered || trailing)
        format.setLeftMargin(0.);
    format.setRightMargin(0.);
    const auto preferred = layout.value("width_cm").toDouble();
    const auto percent = layout.value("percent").toDouble();
    const auto widths = root["widths_cm"].toArray();
    double total = 0;
    int missing = 0;
    for (const auto &width : widths)
        if (width.toDouble() > 0)
            total += width.toDouble();
        else
            ++missing;
    if (missing && total > 0.) {
        double each = preferred > total ? (preferred - total) / missing : total / (widths.size() - missing);
        total += missing * each;
    }
    if (root["autofit"].toBool() && !useGrid) {
        format.clearColumnWidthConstraints();
        format.setWidth(QTextLength(QTextLength::VariableLength, 0));
    } else {
        double cm = preferred > 0 ? preferred : total;
        if (percent > 0.)
            cm = available * percent / 100. / pixelsPerCm;
        if (root["autofit"].toBool() && useGrid && preferred <= 0.)
            cm = qMin(cm, available / pixelsPerCm);
        if (cm > 0. && (centered || trailing)) {
            // Qt 5 normally aligns a narrow table to the page edge and
            // ignores the right text margin. Use a frame spanning the text
            // area and divide the spare space around its actual columns.
            auto spare = qMax(0., available - cm * pixelsPerCm);
            format.setLeftMargin(centered ? spare * .5 : spare);
            format.setRightMargin(centered ? spare * .5 : 0.);
            format.setWidth(QTextLength(QTextLength::PercentageLength, 100.));
        } else if (cm > 0.) {
            format.setWidth(QTextLength(QTextLength::FixedLength, qMax(1., cm * pixelsPerCm + format.leftMargin())));
        } else if (root["autofit"].toBool()) {
            format.setWidth(QTextLength(QTextLength::VariableLength, 0));
        } else if (!imported && widths.isEmpty()) {
            format.setWidth(QTextLength(QTextLength::PercentageLength, 100.));
        }
        if (total > 0.) {
            QVector<QTextLength> constraints;
            double remaining = total;
            for (const auto &width : widths)
                remaining -= width.toDouble();
            for (const auto &width : widths) {
                double n = width.toDouble();
                if (n <= 0.)
                    n = remaining / qMax(1, missing);
                if (percent > 0. || (root["autofit"].toBool() && useGrid))
                    constraints.append(QTextLength(QTextLength::PercentageLength, n * 100. / total));
                else
                    constraints.append(QTextLength(QTextLength::FixedLength, cm * pixelsPerCm * n / total));
            }
            format.setColumnWidthConstraints(constraints);
        }
    }
    // With collapsed borders Qt would otherwise draw a second, uniform
    // frame over individually configured cell edges.
    if (!root["borders"].toObject().isEmpty()) {
        format.setBorder(0);
        format.setBorderStyle(QTextFrameFormat::BorderStyle_None);
    }
    return format;
}

Obj Properties::border(QString edge, int row, int column, QSize grid, const Obj &fallback,
                       QSize span, bool collapsed) const {
    auto local = cells.value({row, column}).value("borders").toObject().value(edge).toObject();
    int r = row, c = column;
    QString other;
    if (edge == "top") {
        --r;
        other = "bottom";
    } else if (edge == "bottom") {
        r += span.height();
        other = "top";
    } else if (edge == "left") {
        --c;
        other = "right";
    } else {
        c += span.width();
        other = "left";
    }
    const bool inside = r >= 0 && c >= 0 && r < grid.height() && c < grid.width();
    if (collapsed && inside) {
        // A cell edge overrides the table grid on both sides. Resolve ties
        // in a stable direction so adjacent cells cannot paint two colours.
        auto adjacent = cells.value({r, c}).value("borders").toObject().value(other).toObject();
        auto weight = [](const Obj &border) {
            QString type = border.value("style").toString();
            if (type == "none")
                return 0.;
            return (type == "double" ? 3. : 1.) * border.value("width_pt").toDouble(.75);
        };
        if (!adjacent.isEmpty() && (local.isEmpty() || weight(adjacent) > weight(local) ||
            (weight(adjacent) == weight(local) && (r < row || c < column))))
            local = adjacent;
    }
    if (!local.isEmpty())
        return local;
    if (inside)
        edge = r == row ? "inside_v" : "inside_h";
    auto borders = root["borders"].toObject();
    return borders.contains(edge) ? borders[edge].toObject() : fallback;
}

QTextCharFormat Properties::cell(QTextCharFormat base, int row, int column, QSize grid, const Obj &fallback,
                                 bool collapsed) const {
    const auto data = cells.value({row, column});
    auto format = base.toTableCellFormat();
    if (data.contains("fill")) {
        auto fill = QColor("#" + data["fill"].toString());
        if (fill.isValid())
            format.setBackground(fill);
    }
    const auto valign = data["valign"].toString();
    if (!valign.isEmpty())
        format.setVerticalAlignment(valign == "center" ? QTextCharFormat::AlignMiddle
                                    : valign == "bottom" ? QTextCharFormat::AlignBottom
                                                         : QTextCharFormat::AlignNormal);
    auto padding = merge(root["padding_cm"].toObject(), data["padding_cm"].toObject());
    const QSize span(base.tableCellColumnSpan(), base.tableCellRowSpan());
    const auto heights = root["heights_cm"].toArray();
    double height = 0.;
    for (int r = row; r < row + span.height(); ++r)
        height += qBound(0., heights.at(r).toDouble(), 55.) * pixelsPerCm;
    if (height > 0 || !padding.isEmpty() || base.hasProperty(QTextFormat::TableCellTopPadding)) {
        auto space = [&](QString key) { return qBound(0., padding[key].toDouble(7. / pixelsPerCm), 5.) * pixelsPerCm; };
        double top = space("top"), bottom = space("bottom");
        // Qt 5 cannot constrain the row directly. Pad only the difference
        // between its requested minimum and the natural paragraph heights.
        const double natural = base.hasProperty(CellHeight) ? base.doubleProperty(CellHeight) : 19.;
        double extra = qMax(0., height - top - bottom - natural);
        double above = valign == "bottom" ? extra : valign == "center" ? extra * .5 : 0.;
        format.setTopPadding(top + above);
        format.setBottomPadding(bottom + extra - above);
        format.setLeftPadding(space("left"));
        format.setRightPadding(space("right"));
    }
    if (root.contains("borders") || data.contains("borders"))
        for (const auto &edge : sides)
            side(format, edge, border(edge, row, column, grid, fallback, span, collapsed));
    return format;
}

void Properties::setBorder(QRect range, QString edge, const Obj &line, bool wholeTable) {
    if (wholeTable) {
        auto borders = root["borders"].toObject();
        borders[edge] = line;
        root["borders"] = borders;
    }
    auto set = [&](int row, int column, QString side) {
        if (wholeTable && !cells.contains({row, column}))
            return;
        auto &cell = cells[{row, column}];
        auto borders = cell.value("borders").toObject();
        if (!wholeTable || borders.contains(side)) {
            borders[side] = line;
            cell["borders"] = borders;
        }
    };
    for (int r = range.top(); r <= range.bottom(); ++r) {
        for (int c = range.left(); c <= range.right(); ++c) {
            if (edge == "top" && r == range.top())
                set(r, c, "top");
            if (edge == "bottom" && r == range.bottom())
                set(r, c, "bottom");
            if (edge == "left" && c == range.left())
                set(r, c, "left");
            if (edge == "right" && c == range.right())
                set(r, c, "right");
            if (edge == "inside_h" && r < range.bottom()) {
                set(r, c, "bottom");
                set(r + 1, c, "top");
            }
            if (edge == "inside_v" && c < range.right()) {
                set(r, c, "right");
                set(r, c + 1, "left");
            }
        }
    }
}

void Properties::update(QTextTable *table) const {
    if (!table || (root.isEmpty() && cells.isEmpty()))
        return;
    auto action = table->firstCursorPosition();
    action.beginEditBlock();
    auto next = frame(table->format(), documentPage(table->document()));
    if (next != table->format())
        table->setFormat(next);
    QSize grid(table->columns(), table->rows());
    auto fallback = borderLine(style(table->format()).value("border").toString("9AACC4"));
    for (int r = 0; r < grid.height(); ++r) {
        for (int c = 0; c < grid.width(); ++c) {
            auto target = table->cellAt(r, c);
            if (target.row() != r || target.column() != c)
                continue;
            auto before = target.format();
            auto after = cell(before, r, c, grid, fallback, next.borderCollapse());
            if (before != after)
                target.setFormat(after);
        }
    }
    action.endEditBlock();
}

void reflow(QTextDocument *document) {
    auto root = document->rootFrame();
    const auto page = documentPage(document);
    for (auto it = root->begin(); !it.atEnd(); ++it) {
        auto table = qobject_cast<QTextTable *>(it.currentFrame());
        if (!table)
            continue;
        auto before = table->format();
        auto after = Properties(before).frame(before, page);
        if (before != after)
            table->setFormat(after);
    }
}

Obj propertiesPatch(int index, const Obj &value) {
    return {{"op", "patch_table_properties"}, {"table", index}, {"properties", value}};
}

void structure(QTextTable *table, Properties saved, bool row, int index, bool remove, bool duplicate) {
    for (auto key : row ? QStringList{"heights_cm", "height_rules"} : QStringList{"widths_cm"}) {
        auto data = saved.root.value(key).toArray();
        if (data.isEmpty())
            continue;
        if (remove)
            data.removeAt(index);
        else {
            int from = qBound(0, duplicate ? index - 1 : index, data.size() - 1);
            data.insert(index, data.at(from));
        }
        saved.root[key] = data;
    }
    QMap<Position, Obj> moved;
    for (auto it = saved.cells.begin(); it != saved.cells.end(); ++it) {
        auto pos = it.key();
        auto &value = row ? pos.first : pos.second;
        if (remove && value == index)
            continue;
        if (value >= index)
            value += remove ? -1 : 1;
        moved.insert(pos, it.value());
        if (duplicate && value == index - 1)
            moved.insert({index, pos.second}, it.value());
    }
    saved.cells.swap(moved);
    apply(table, style(table->format()));
    if (saved.root.isEmpty() && saved.cells.isEmpty()) {
        auto format = table->format();
        if (format.hasProperty(Property)) {
            format.clearProperty(Property);
            table->setFormat(format);
        }
    } else {
        saved.update(table);
    }
}

QRect selection(QTextCursor cursor) {
    auto table = cursor.currentTable();
    if (!table)
        return {};
    if (cursor.hasComplexSelection()) {
        int row, rows, col, columns;
        cursor.selectedTableCells(&row, &rows, &col, &columns);
        if (row >= 0 && col >= 0)
            return QRect(col, row, columns, rows);
    }
    auto at = table->cellAt(cursor);
    return at.isValid() ? QRect(at.column(), at.row(), 1, 1) : QRect();
}

QTextCursor select(QTextTable *table, QRect range) {
    auto cursor = table->cellAt(range.top(), range.left()).firstCursorPosition();
    cursor.setPosition(table->cellAt(range.bottom(), range.right()).lastPosition(), QTextCursor::KeepAnchor);
    return cursor;
}

double pageWidth(QTextTable *table) {
    auto doc = table->document();
    auto frame = doc->rootFrame()->frameFormat();
    return qBound(.1, (doc->pageSize().width() - frame.leftMargin() - frame.rightMargin() - 4.) / pixelsPerCm, 55.);
}

QPointF cellOrigin(QTextTable *table, int row, int column) {
    auto cell = table->cellAt(row, column);
    auto block = cell.firstCursorPosition().block();
    auto box = table->document()->documentLayout()->blockBoundingRect(block);
    auto format = cell.format().toTableCellFormat();
    auto pad = [&](QTextFormat::Property key) {
        return format.hasProperty(key) ? format.doubleProperty(key) : table->format().cellPadding();
    };
    return box.topLeft() - QPointF(pad(QTextFormat::TableCellLeftPadding), pad(QTextFormat::TableCellTopPadding));
}

QRectF tableRect(QTextTable *table) {
    // Qt 5 reports a table frame origin inside the first cell's padding.
    auto size = table->document()->documentLayout()->frameBoundingRect(table).size();
    const auto format = table->format();
    size.setWidth(qMax(1., size.width() - format.leftMargin() - format.rightMargin()));
    size.setHeight(qMax(1., size.height() - format.topMargin() - format.bottomMargin()));
    return QRectF(cellOrigin(table, 0, 0), size);
}

QVector<double> columnWidths(QTextTable *table) {
    auto model = Properties(table->format());
    auto list = model.root.value("widths_cm").toArray();
    const auto bounds = tableRect(table);
    const int count = table->columns();
    const auto constraints = table->format().columnWidthConstraints();
    QVector<double> result;
    for (int i = 0; i < count; ++i) {
        double value = list.at(i).toDouble();
        // The first row may be a single merged title. Use the actual
        // grid ratios instead of measuring that same title repeatedly.
        if (constraints.size() == count && constraints.at(i).type() == QTextLength::PercentageLength) {
            value = constraints.at(i).value(bounds.width()) / pixelsPerCm;
        } else if (value <= 0 || model.root.value("autofit").toBool()) {
            for (int row = 0; row < table->rows(); ++row) {
                auto cell = table->cellAt(row, i);
                if (cell.columnSpan() > 1)
                    continue;
                double next = i + 1 < count ? cellOrigin(table, row, i + 1).x() : bounds.right();
                value = (next - cellOrigin(table, row, i).x()) / pixelsPerCm;
                break;
            }
        }
        if (value <= 0)
            value = pageWidth(table) / count;
        result.append(qBound(.1, value, 55.));
    }
    return result;
}

double rowTop(QTextTable *table, int row) {
    // Merged, vertically centred cells can begin halfway down the row.
    // Prefer the uppermost block that actually starts in this row.
    double y = std::numeric_limits<double>::max();
    for (int i = 0; i < table->columns(); ++i) {
        auto cell = table->cellAt(row, i);
        if (cell.row() == row && cell.column() == i)
            y = qMin(y, cellOrigin(table, row, i).y());
    }
    return y == std::numeric_limits<double>::max() ? cellOrigin(table, row, 0).y() : y;
}

QVector<double> rowHeights(QTextTable *table) {
    auto model = Properties(table->format());
    auto list = model.root.value("heights_cm").toArray();
    const auto bounds = tableRect(table);
    QVector<double> result;
    for (int row = 0; row < table->rows(); ++row) {
        double height = list.at(row).toDouble();
        if (height <= 0) {
            double next = row + 1 < table->rows() ? rowTop(table, row + 1) : bounds.bottom();
            height = (next - rowTop(table, row)) / pixelsPerCm;
        }
        result.append(qBound(.1, height, 55.));
    }
    return result;
}

void columns(Properties &model, QVector<double> widths) {
    Array list;
    for (double width : widths)
        list.append(qBound(.1, width, 55.));
    model.root["widths_cm"] = list;
    model.root["autofit"] = false;
}

void height(Properties &model, int count, int first, int last, double cm, QString rule) {
    auto heights = resized(model.root.value("heights_cm").toArray(), count);
    auto rules = resized(model.root.value("height_rules").toArray(), count);
    for (int i = first; i <= last; ++i) {
        heights[i] = cm;
        rules[i] = cm == 0 ? QString("auto") : rule;
    }
    model.root["heights_cm"] = heights;
    model.root["height_rules"] = rules;
}

void resize(QTextCursor cursor, SizeAction action) {
    auto table = cursor.currentTable();
    if (!table)
        return;
    auto range = selection(cursor);
    if (range.isEmpty())
        return;
    Properties props(table->format());
    if (action == SizeAction::EqualHeights) {
        auto heights = rowHeights(table);
        int first = range.height() > 1 ? range.top() : 0;
        int last = range.height() > 1 ? range.bottom() : heights.size() - 1;
        auto maximum = *std::max_element(heights.begin() + first, heights.begin() + last + 1);
        height(props, heights.size(), first, last, maximum);
    } else if (action == SizeAction::FitText) {
        props.root["autofit"] = true;
    } else {
        auto widths = columnWidths(table);
        if (action == SizeAction::FitPage) {
            const double factor = pageWidth(table) / std::accumulate(widths.begin(), widths.end(), 0.);
            for (double &width : widths)
                width *= factor;
        } else {
            int first = range.width() > 1 ? range.left() : 0;
            int last = range.width() > 1 ? range.right() : widths.size() - 1;
            const double width = std::accumulate(widths.begin() + first, widths.begin() + last + 1, 0.) / (last - first + 1);
            std::fill(widths.begin() + first, widths.begin() + last + 1, width);
        }
        columns(props, widths);
    }
    props.update(table);
}
} // namespace blueTable
