#pragma once
#include "borders.h"
#include "conditional.h"
#include <array>

// A table style is a view over a grid, independent of both cell XFs and
// Word table styles. Rendering must never materialize it as direct formatting.
namespace ExcelTables {
struct Part {
    Obj values;
    Borders::Cell lines{};
    int size = 1;
};
enum Region {
    Whole, FirstRow, SecondRow, FirstCol, SecondCol, Last, First, Header, Total,
    FirstHeader, LastHeader, FirstTotal, LastTotal, Count
};
using Style = std::array<Part, Count>;

struct Table {
    Obj info;
    QRect area;
    QVector<int> hiddenRows;
    Style style;
    bool header() const { return info["header"].toBool(); }
    bool totals() const { return info["totals"].toBool(); }
    QString name() const { return info["name"].toString(); }
    QString title() const { return info["style"].toString(); }
    bool contains(int row, int column) const { return area.contains(column, row); }
    Part appearance(int row, int column) const;
};

class Collection {
    WorkbookColors palette;
    QHash<QString, Style> custom;
    QVector<Part> dxfs;
public:
    QVector<Table> objects;
    bool empty() const { return objects.isEmpty(); }
    const Table *at(int row, int column) const;
    void read(const Array &objects, const QByteArray &styles, const WorkbookColors &colors, const Array &rows);
    Style style(const QString &name) const;
    Part appearance(const Table &table, int row, int column) const;
};
}

QVector<Obj> differentialStyles(const QByteArray &styles, const WorkbookColors &colors,
                                QVector<Borders::Cell> *edges = nullptr);
