#include "picturehandles.h"
#include "equation.h"

namespace pictures {
namespace {
const QColor blue("#175bc4");
const QVector<QPoint> handles{{-1, -1}, {1, -1}, {1, 1}, {-1, 1}, {0, -1}, {1, 0}, {0, 1}, {-1, 0}};

QPoint position(QRect frame, QPoint axis) {
    return {axis.x() < 0 ? frame.left() : axis.x() > 0 ? frame.right() : frame.center().x(),
            axis.y() < 0 ? frame.top() : axis.y() > 0 ? frame.bottom() : frame.center().y()};
}

bool visible(QRect frame, QPoint axis) {
    if (frame.width() < 16 || frame.height() < 16)
        return axis == QPoint(1, 1);
    return (axis.x() || frame.width() >= 38) && (axis.y() || frame.height() >= 38);
}

bool ordinary(QTextCursor cursor) {
    if (cursor.currentTable() || cursor.currentList() || cursor.hasComplexSelection())
        return false;
    auto block = cursor.block();
    for (auto f = block.begin(); !f.atEnd(); ++f)
        if (equations::isEquation(f.fragment().charFormat()))
            return false;
    return true;
}

void badge(QPainter &p, QPoint corner, QString text, QColor color) {
    auto size = p.fontMetrics().size(Qt::TextSingleLine, text) + QSize(16, 8);
    QRect label(corner - QPoint(0, size.height() + 10), size);
    label.moveLeft(qBound(0, label.left(), qMax(0, p.viewport().width() - label.width())));
    label.moveTop(qBound(0, label.top(), qMax(0, p.viewport().height() - label.height())));
    p.fillRect(label, color);
    p.setPen(Qt::white);
    p.drawText(label, Qt::AlignCenter, text);
}
} // namespace

QPoint handleAt(QRect frame, QPoint point) {
    if (frame.isEmpty())
        return {};
    for (auto axis : handles) {
        auto delta = point - position(frame, axis);
        if (qAbs(delta.x()) <= 7 && qAbs(delta.y()) <= 7 && visible(frame, axis))
            return axis;
    }
    return {};
}

Qt::CursorShape pointer(QPoint axis) {
    if (axis.isNull())
        return Qt::SizeAllCursor;
    if (!axis.x())
        return Qt::SizeVerCursor;
    if (!axis.y())
        return Qt::SizeHorCursor;
    return axis.x() == axis.y() ? Qt::SizeFDiagCursor : Qt::SizeBDiagCursor;
}

void outline(QPainter &p, QRect frame, bool dragging) {
    if (frame.isEmpty())
        return;
    p.save();
    p.setPen(QPen(Qt::white, 3));
    p.drawRect(frame);
    p.setPen(QPen(blue, 1, dragging ? Qt::DashLine : Qt::SolidLine));
    p.drawRect(frame);
    p.setRenderHint(QPainter::Antialiasing);
    p.setPen(QPen(blue, 1.8));
    p.setBrush(Qt::white);
    for (auto axis : handles) {
        if (!visible(frame, axis))
            continue;
        auto at = position(frame, axis);
        if (axis.x() && axis.y())
            p.drawEllipse(at, 5, 5);
        else
            p.drawRoundedRect(QRect(at - QPoint(4, 4), QSize(8, 8)), 2., 2.);
    }
    p.restore();
}

Drag::Drag(QTextCursor source, QPoint position, QPoint handle, QRect frame)
    : cursor(source), press(position), axis(handle), original(frame), preview(frame),
      revision(source.document()->revision()) {}

void Drag::track(QTextEdit *edit, QMouseEvent *event, QSize bounds) {
    const auto delta = event->pos() - press;
    if (axis.isNull()) {
        active = delta.manhattanLength() >= QApplication::startDragDistance();
        copying = event->modifiers() & Qt::ControlModifier;
        destination = {};
        if (active && edit->viewport()->rect().contains(event->pos())) {
            auto target = edit->cursorForPosition(event->pos());
            if ((copying || target.position() < cursor.selectionStart() ||
                 target.position() > cursor.selectionEnd()) && ordinary(target))
                destination = target;
        }
        edit->viewport()->setCursor(!active ? Qt::ClosedHandCursor : destination.isNull() ? Qt::ForbiddenCursor :
                                    copying ? Qt::DragCopyCursor : Qt::DragMoveCursor);
        // Keep the text insertion point visible. A thumbnail follows the
        // pointer even for page-wide originals and at high zoom.
        auto size = fit(original.size(), QSize(176, 108));
        preview = QRect(event->pos() + QPoint(18, 30), size);
        if (preview.right() > edit->viewport()->width() - 8)
            preview.moveRight(event->pos().x() - 18);
        if (preview.bottom() > edit->viewport()->height() - 8)
            preview.moveBottom(event->pos().y() - 16);
    } else {
        active = !delta.isNull();
        auto size = original.size();
        QPoint movement(delta.x() * axis.x(), delta.y() * axis.y());
        bool corner = axis.x() && axis.y();
        if (corner != event->modifiers().testFlag(Qt::ShiftModifier)) {
            QPointF direction(axis.x() ? size.width() : 0, axis.y() ? size.height() : 0);
            auto scale = 1. + QPointF::dotProduct(movement, direction) / QPointF::dotProduct(direction, direction);
            size = fit({qMax(1, qRound(size.width() * scale)), qMax(1, qRound(size.height() * scale))}, bounds);
        } else {
            size = (size + QSize(movement.x(), movement.y())).expandedTo({1, 1}).boundedTo(bounds);
        }
        preview = QRect(original.topLeft(), size);
        if (axis.x() < 0)
            preview.moveRight(original.right());
        if (axis.y() < 0)
            preview.moveBottom(original.bottom());
    }
    edit->viewport()->update();
}

void Drag::paint(QTextEdit *edit, QPainter &p) const {
    if (!active) {
        outline(p, original);
        return;
    }
    p.save();
    auto image = fromSelection(cursor).pixels;
    if (axis.isNull()) {
        p.fillRect(preview.translated(3, 3), QColor(15, 42, 94, 40));
        p.fillRect(preview, Qt::white);
        p.setRenderHint(QPainter::SmoothPixmapTransform);
        p.drawImage(preview, image);
        p.setPen(blue);
        p.drawRect(preview);
    } else {
        p.setOpacity(.5);
        p.drawImage(preview, image);
        p.setOpacity(1.);
        outline(p, preview, true);
    }
    if (!axis.isNull()) {
        const auto cm = [](int pixels) { return QLocale(QLocale::Russian).toString(pixels * 2.54 / 96., 'f', 2); };
        auto text = QString("%1 × %2 см    %3 × %4 пкс").arg(cm(preview.width()), cm(preview.height()))
                        .arg(preview.width()).arg(preview.height());
        badge(p, preview.topLeft(), text, blue);
    } else if (destination.isNull()) {
        badge(p, preview.topLeft(), "Выберите место в тексте", QColor("#8e3f36"));
    } else {
        auto caret = edit->cursorRect(destination);
        p.fillRect(caret.adjusted(-2, -2, 2, 2), Qt::white);
        p.fillRect(caret.adjusted(-1, -1, 1, 1), blue);
        badge(p, preview.topLeft(), copying ? "Копировать в текст" : "Переместить в текст", blue);
    }
    p.restore();
}

void Drag::finish(QTextEdit *edit, const std::function<void(QTextCursor, Source)> &copy) {
    if (!active || edit->isReadOnly() || cursor != edit->textCursor() ||
        revision != edit->document()->revision() || !cursor.charFormat().isImageFormat())
        return;
    auto format = cursor.charFormat().toImageFormat();
    if (!axis.isNull()) {
        if (preview.size() != original.size()) {
            format.setWidth(preview.width());
            format.setHeight(preview.height());
            cursor.setCharFormat(format);
            edit->setTextCursor(cursor);
        }
    } else if (!destination.isNull()) {
        if (copying) {
            if (copy)
                copy(destination, fromSelection(cursor));
            return;
        }
        cursor.beginEditBlock();
        // Both positions track the same document. Removing the source
        // adjusts the drop cursor automatically, including across blocks.
        cursor.removeSelectedText();
        destination.insertImage(format);
        cursor.endEditBlock();
        destination.setPosition(destination.position() - 1, QTextCursor::KeepAnchor);
        edit->setTextCursor(destination);
    }
}
} // namespace pictures
