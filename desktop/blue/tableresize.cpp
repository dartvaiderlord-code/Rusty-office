#include "tableresize.h"

namespace blueTable {
namespace {
int divider(QTextEdit *edit, QTextTable *table, int row, bool column, int index, QRect frame) {
    if (column && index + 1 == table->columns())
        return frame.right();
    if (!column && index + 1 == table->rows())
        return frame.bottom();
    return column ? qRound(cellOrigin(table, row, index + 1).x()) - edit->horizontalScrollBar()->value()
                  : qRound(rowTop(table, index + 1)) - edit->verticalScrollBar()->value();
}
} // namespace

std::optional<Resize> nearEdge(QTextEdit *edit, QPoint point) {
    if (edit->isReadOnly())
        return {};
    auto cursor = edit->cursorForPosition(point);
    if (!cursor.currentTable())
        cursor = edit->cursorForPosition(point - QPoint(4, 4));
    auto table = cursor.currentTable();
    if (!table)
        return {};
    auto cell = table->cellAt(cursor);
    if (!cell.isValid())
        return {};
    auto bounds = tableRect(table);
    auto frame = bounds.translated(-edit->horizontalScrollBar()->value(),
                                   -edit->verticalScrollBar()->value()).toAlignedRect();
    if (!frame.adjusted(-4, -4, 4, 4).contains(point))
        return {};
    for (bool column : {true, false}) {
        int first = column ? cell.column() : cell.row();
        int last = first + (column ? cell.columnSpan() : cell.rowSpan()) - 1;
        for (int index : {first - 1, last}) {
            if (index < 0)
                continue;
            int edge = divider(edit, table, cell.row(), column, index, frame);
            if (qAbs(edge - (column ? point.x() : point.y())) <= 4) {
                Resize result;
                result.table = table;
                result.frame = frame;
                result.start = point;
                result.index = index;
                result.column = column;
                result.edge = edge;
                result.revision = table->document()->revision();
                return result;
            }
        }
    }
    return {};
}

void Resize::begin() {
    if (column) {
        widths = columnWidths(table);
        initial = widths.at(index);
    } else {
        initial = rowHeights(table).at(index);
    }
    preview = initial;
}

void Resize::move(QPoint pos) {
    double change = column ? pos.x() - start.x() : pos.y() - start.y();
    double limit = 55.;
    // An inner divider transfers width between the two adjacent columns.
    // The rightmost edge changes the overall preferred table width.
    if (column && index + 1 < widths.size())
        limit = qMin(limit, initial + widths.at(index + 1) - .1);
    preview = qBound(.1, initial + change / pixelsPerCm, qMax(.1, limit));
}

void Resize::draw(QPainter &p) const {
    int pos = edge + qRound((preview - initial) * pixelsPerCm);
    p.save();
    p.setPen(QPen(QColor("#175BC4"), 2, Qt::DashLine));
    if (column)
        p.drawLine(pos, frame.top(), pos, frame.bottom());
    else
        p.drawLine(frame.left(), pos, frame.right(), pos);
    auto label = QLocale(QLocale::Russian).toString(preview, 'f', 2) + " см";
    auto size = p.fontMetrics().size(Qt::TextSingleLine, label) + QSize(14, 8);
    auto point = column ? QPoint(pos + 9, start.y() - size.height() - 8)
                        : QPoint(start.x() + 10, pos + 8);
    point.setX(qBound(0, point.x(), qMax(0, p.viewport().width() - size.width())));
    point.setY(qBound(0, point.y(), qMax(0, p.viewport().height() - size.height())));
    p.fillRect(QRect(point, size), QColor("#175BC4"));
    p.setPen(Qt::white);
    p.drawText(QRect(point, size), Qt::AlignCenter, label);
    p.restore();
}

void Resize::commit() {
    if (!table || table->document()->revision() != revision || qAbs(preview - initial) < .005)
        return;
    Properties model(table->format());
    if (column) {
        widths[index] = preview;
        if (index + 1 < widths.size())
            widths[index + 1] += initial - preview;
        columns(model, widths);
    } else {
        auto rule = model.root.value("height_rules").toArray().at(index).toString();
        height(model, table->rows(), index, index, preview, rule == "exact" ? "exact" : "at_least");
    }
    model.update(table);
}
} // namespace blueTable
