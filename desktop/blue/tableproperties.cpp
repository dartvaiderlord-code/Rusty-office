#include "tableproperties.h"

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
    auto width = style == QTextFrameFormat::BorderStyle_None ? 0. : qMax(.5, line["width_pt"].toDouble(.75) / .75);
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

Properties::Properties(const QTextTableFormat &format) : Properties(format.property(Property).toJsonObject()) {}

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
    if (root.contains("header"))
        root["header"] = style["header"];
    if (root.contains("borders")) {
        Obj borders;
        for (const auto &edge : edges)
            borders[edge] = borderLine(style["border"].toString());
        root["borders"] = borders;
    }
}

QTextTableFormat Properties::frame(QTextTableFormat format) const {
    auto data = value();
    if (data.isEmpty())
        return format;
    format.setProperty(Property, data);
    if (root.contains("align")) {
        auto align = root["align"].toString();
        format.setAlignment(align == "center" ? Qt::AlignHCenter : align == "right" ? Qt::AlignRight : Qt::AlignLeft);
    }
    if (root.contains("header"))
        format.setHeaderRowCount(root["header"].toBool() ? 1 : 0);
    if (root["autofit"].toBool()) {
        format.clearColumnWidthConstraints();
        format.setWidth(QTextLength(QTextLength::VariableLength, 0));
    } else {
        auto widths = root["widths_cm"].toArray();
        QVector<QTextLength> constraints;
        double total = 0;
        for (const auto &width : widths) {
            if (!width.isDouble() || width.toDouble() <= 0.) {
                constraints.clear();
                break;
            }
            auto pixels = qBound(.1, width.toDouble(), 55.) * pixelsPerCm;
            constraints.append(QTextLength(QTextLength::FixedLength, pixels));
            total += pixels;
        }
        if (!constraints.isEmpty()) {
            format.setColumnWidthConstraints(constraints);
            format.setWidth(QTextLength(QTextLength::FixedLength, total));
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

Obj Properties::border(QString edge, int row, int column, QSize grid, const Obj &fallback) const {
    const auto local = cells.value({row, column})["borders"].toObject();
    if (local.contains(edge))
        return local[edge].toObject();
    if ((edge == "top" && row > 0) || (edge == "bottom" && row < grid.height() - 1))
        edge = "inside_h";
    if ((edge == "left" && column > 0) || (edge == "right" && column < grid.width() - 1))
        edge = "inside_v";
    auto borders = root["borders"].toObject();
    return borders.contains(edge) ? borders[edge].toObject() : fallback;
}

QTextCharFormat Properties::cell(QTextCharFormat base, int row, int column, QSize grid, const Obj &fallback) const {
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
    const double height = qBound(0., root["heights_cm"].toArray().at(row).toDouble(), 55.) * pixelsPerCm;
    if (height > 0 || !padding.isEmpty() || base.hasProperty(QTextFormat::TableCellTopPadding)) {
        auto space = [&](QString key) { return qBound(0., padding[key].toDouble(7. / pixelsPerCm), 5.) * pixelsPerCm; };
        double top = space("top"), bottom = space("bottom");
        // Qt 5 has no row-height constraint. Use space around a normal line
        // for its minimum and let additional content expand the row.
        double extra = qMax(0., height - top - bottom - 19.);
        double above = valign == "bottom" ? extra : valign == "center" ? extra * .5 : 0.;
        format.setTopPadding(top + above);
        format.setBottomPadding(bottom + extra - above);
        format.setLeftPadding(space("left"));
        format.setRightPadding(space("right"));
    }
    if (root.contains("borders") || data.contains("borders"))
        for (const auto &edge : sides)
            side(format, edge, border(edge, row, column, grid, fallback));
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
    auto next = frame(table->format());
    if (next != table->format())
        table->setFormat(next);
    QSize grid(table->columns(), table->rows());
    auto fallback = borderLine(style(table->format()).value("border").toString("9AACC4"));
    for (int r = 0; r < grid.height(); ++r) {
        for (int c = 0; c < grid.width(); ++c) {
            auto target = table->cellAt(r, c);
            auto before = target.format();
            auto after = cell(before, r, c, grid, fallback);
            if (before != after)
                target.setFormat(after);
        }
    }
    action.endEditBlock();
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
    return QRectF(cellOrigin(table, 0, 0), size);
}

QVector<double> columnWidths(QTextTable *table) {
    auto model = Properties(table->format());
    auto list = model.root.value("widths_cm").toArray();
    const auto bounds = tableRect(table);
    const int count = table->columns();
    QVector<double> result;
    for (int i = 0; i < count; ++i) {
        double value = list.at(i).toDouble();
        if (value <= 0 || model.root.value("autofit").toBool()) {
            double next = i + 1 < count ? cellOrigin(table, 0, i + 1).x() : bounds.right();
            value = (next - cellOrigin(table, 0, i).x()) / pixelsPerCm;
        }
        if (value <= 0)
            value = pageWidth(table) / count;
        result.append(qBound(.1, value, 55.));
    }
    return result;
}

QVector<double> rowHeights(QTextTable *table) {
    auto model = Properties(table->format());
    auto list = model.root.value("heights_cm").toArray();
    const auto bounds = tableRect(table);
    QVector<double> result;
    for (int row = 0; row < table->rows(); ++row) {
        double height = list.at(row).toDouble();
        if (height <= 0) {
            double next = row + 1 < table->rows() ? cellOrigin(table, row + 1, 0).y() : bounds.bottom();
            height = (next - cellOrigin(table, row, 0).y()) / pixelsPerCm;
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
