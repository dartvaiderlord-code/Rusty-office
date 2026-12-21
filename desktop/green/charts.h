#pragma once
#include "engine.h"
#include <QtWidgets>

namespace SheetCharts {
struct Series {
    QString name;
    QStringList labels;
    QVector<double> values; // NaN represents a gap, never a zero.
    QColor color;
};
struct Chart {
    enum Type { Unsupported, Column, Bar, Line, Pie } type = Unsupported;
    QString title, categoriesTitle, valuesTitle, problem;
    QVector<Series> series;
    bool cached = false;
    int count() const;
    QString label(int index) const;
};
QVector<Chart> read(Engine &engine, const QString &sheet);
void paint(QPainter &p, QRect bounds, const Chart &chart);
void show(QWidget *parent, Worker &worker, const QString &sheet);
} // namespace SheetCharts
