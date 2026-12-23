#pragma once
#include "engine.h"
#include <QtWidgets>

namespace SheetCharts {
struct Series {
    QString name;
    QStringList labels;
    QVector<double> values; // NaN represents a gap, never a zero.
    QColor color;
    QVector<double> xValues;
    QColor markerColor;
    QString marker;
    double markerSize = 6, lineWidth = 2;
    bool connected = false;
};
struct Axis {
    double minimum = qQNaN(), maximum = qQNaN(), major = qQNaN();
    bool reverse = false;
};
struct Chart {
    enum Type { Unsupported, Column, Bar, Line, Pie, Scatter } type = Unsupported;
    QString title, categoriesTitle, valuesTitle, problem;
    QVector<Series> series;
    Axis xAxis, yAxis;
    bool cached = false, straightApproximation = false;
    int count() const;
    QString label(int index) const;
};
QVector<Chart> read(Engine &engine, const QString &sheet);
void paint(QPainter &p, QRect bounds, const Chart &chart);
void show(QWidget *parent, Worker &worker, const QString &sheet);
} // namespace SheetCharts
