#pragma once
#include "borders.h"
#include <QtWidgets>

namespace Borders {
enum Preset {
    Clear, Outline, Interior, GridLines, Below, Above, Before, After, BoldOutline,
    BoldBelow, DoubleBelow, AboveBelow, AboveDoubleBelow
};
QString title(Preset preset);

// Unset and explicitly erased edges must remain distinct. This also lets
// a user adjust just one side of ranges with mixed existing styles.
struct Patch {
    Cell lines{};
    std::array<bool, EdgeCount> touched{};
    void set(Edge side, Line line) {
        touched[side] = true;
        lines[side] = line;
    }
    bool empty() const;
    Obj sides(QSize size) const;
};
Patch preset(Preset option, Line pen = {Thin});
QIcon icon(const Patch &pattern, int size);

class Preview : public QWidget {
    Summary original;
    Patch changes;
    Edge hovering = EdgeCount;
    QRect frame() const;
    QVector<QLineF> segments(Edge side) const;
    Edge hit(QPoint point) const;
    void change(Edge side, Line target);
    void paintEvent(QPaintEvent *) override;
    void mousePressEvent(QMouseEvent *event) override;
    void mouseMoveEvent(QMouseEvent *event) override;
    void leaveEvent(QEvent *) override;
public:
    explicit Preview(const Summary &summary);
    std::function<void()> changed;
    Line pen{Thin};
    Line current(Edge side) const;
    bool mixed(Edge side) const;
    void toggle(Edge side);
    void apply(Preset option);
    void reset() { changes = {}; update(); changed(); }
    Patch result() const { return changes; }
};

class Dialog : public QDialog {
    Preview *preview;
    QListWidget *styles = new QListWidget;
    QPushButton *apply = nullptr, *custom = nullptr;
    std::array<QToolButton *, EdgeCount> sides{};
    QVector<QToolButton *> palette;
    QLabel *info = new QLabel;
    void updateColor(QColor color);
    void refresh();
public:
    Dialog(QWidget *parent, const Summary &summary, QString address, Line initial);
    Patch result() const { return preview->result(); }
    Line pen() const { return preview->pen; }
};
}
