#pragma once
#include "pictures.h"

namespace pictures {
// An axis value of -1/0/1 denotes the leading edge, the middle, or the
// trailing edge. The centre of the frame is reserved for moving the image.
struct Drag {
    QTextCursor cursor, destination;
    QPoint press, axis;
    QRect original, preview;
    int revision;
    bool copying = false, active = false;
    Drag(QTextCursor source, QPoint position, QPoint handle, QRect frame);
    void track(QTextEdit *edit, QMouseEvent *event, QSize bounds);
    void paint(QTextEdit *edit, QPainter &p) const;
    void finish(QTextEdit *edit, const std::function<void(QTextCursor, Source)> &copy);
};
void outline(QPainter &p, QRect frame, bool dragging = false);
QPoint handleAt(QRect frame, QPoint point);
Qt::CursorShape pointer(QPoint axis);
} // namespace pictures
