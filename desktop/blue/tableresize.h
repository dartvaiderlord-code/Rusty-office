#pragma once
#include "tableproperties.h"

namespace blueTable {
struct Resize {
    QPointer<QTextTable> table;
    QRect frame;
    QPoint start;
    int index;
    bool column;
    int edge;
    int revision;
    QVector<double> widths;
    double initial = 0, preview = 0;
    void begin();
    void move(QPoint pos);
    void draw(QPainter &p) const;
    void commit();
};
std::optional<Resize> nearEdge(QTextEdit *edit, QPoint point);
} // namespace blueTable
