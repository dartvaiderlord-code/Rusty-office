#pragma once
#include "engine.h"
#include <QtGui>
#include <array>

class WorkbookColors;
struct Sheet;

namespace Borders {
enum Edge { Left, Right, Top, Bottom, InsideH, InsideV, Up, Down, EdgeCount };
enum Pattern {
    None, Hair, Dotted, Dashed, DashDot, DashDotDot, Thin, MediumDashed,
    MediumDashDot, MediumDashDotDot, SlantDashDot, Medium, Thick, Double, PatternCount
};
struct Line {
    Pattern pattern = None;
    QRgb ink = qRgb(0, 0, 0);
    explicit operator bool() const { return pattern != None; }
    bool operator==(const Line &other) const {
        return pattern == other.pattern && (!*this || ink == other.ink);
    }
    bool operator!=(const Line &other) const { return !(*this == other); }
    Obj json() const;
};
using Cell = std::array<Line, EdgeCount>;
struct Summary {
    Cell lines{};
    std::array<bool, EdgeCount> mixed{};
    bool rows = false, columns = false;
    bool enabled(Edge side) const {
        return (side != InsideH || rows) && (side != InsideV || columns);
    }
};
struct Section {
    int index;
    int start;
    int end;
};

QString key(Edge side);
QString label(Edge side);
QString style(Pattern pattern);
QString label(Pattern pattern);
Cell read(QXmlStreamReader &reader, const WorkbookColors &colors);
Summary summarize(const Sheet &sheet, const QVector<QRect> &ranges);
void draw(QPainter &p, QLineF segment, Line line, double zoom = 1.);
void paint(QPainter &p, const Sheet &sheet, const QVector<Section> &rows, const QVector<Section> &columns,
           double zoom, const QList<QRect> &merged = {});
}
