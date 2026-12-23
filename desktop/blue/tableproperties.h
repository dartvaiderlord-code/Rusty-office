#pragma once
#include "tables.h"

namespace blueTable {
constexpr int Layout = QTextFormat::UserProperty + 74;
constexpr int CellHeight = QTextFormat::UserProperty + 75;
constexpr double pixelsPerCm = 96. / 2.54;
using Position = QPair<int, int>;
const QStringList sides{"top", "bottom", "left", "right"};
const QStringList edges{"top", "bottom", "left", "right", "inside_h", "inside_v"};

// Coordinates are always (row, column) in the model. A QRect selection
// uses x for the column and y for the row, with inclusive right/bottom.
struct Properties {
    Obj root;
    QMap<Position, Obj> cells;
    Array inheritedFills;
    Properties() = default;
    explicit Properties(Obj value);
    explicit Properties(const QTextTableFormat &format);
    Obj value() const;
    Obj difference(const Properties &before, bool restyle) const;
    bool removesProperties(const Properties &before) const;
    void followStyle(const Obj &style);
    QTextTableFormat frame(QTextTableFormat format, const Obj &page) const;
    QTextCharFormat cell(QTextCharFormat base, int row, int column, QSize grid, const Obj &fallback,
                         bool collapsed = true) const;
    Obj border(QString edge, int row, int column, QSize grid, const Obj &fallback,
               QSize span = {1, 1}, bool collapsed = true) const;
    void setBorder(QRect range, QString edge, const Obj &line, bool wholeTable);
    void update(QTextTable *table) const;
};

Obj borderLine(QString color);
Obj propertiesPatch(int table, const Obj &value);
void reflow(QTextDocument *document);
void structure(QTextTable *table, Properties saved, bool row, int index, bool remove, bool duplicate);
QRect selection(QTextCursor cursor);
QTextCursor select(QTextTable *table, QRect range);
QPointF cellOrigin(QTextTable *table, int row, int column);
QRectF tableRect(QTextTable *table);
QVector<double> columnWidths(QTextTable *table);
double rowTop(QTextTable *table, int row);
QVector<double> rowHeights(QTextTable *table);
double pageWidth(QTextTable *table);
void columns(Properties &model, QVector<double> widths);
void height(Properties &model, int count, int first, int last, double cm, QString rule = "at_least");
enum class SizeAction { EqualWidths, EqualHeights, FitPage, FitText };
void resize(QTextCursor cursor, SizeAction action);
bool options(QWidget *parent, QTextCursor cursor, int tab);
void menu(QTextEdit *edit, QMenu *menu, QTextCursor cursor, std::function<void(QTextCursor, int)> open);
} // namespace blueTable
