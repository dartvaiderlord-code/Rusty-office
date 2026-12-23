#pragma once
#include "document.h"
#include <QtWidgets>

namespace blueTable {
struct Choice {
    int rows = 4;
    int columns = 3;
    Obj style;
};

Obj style(const QTextTableFormat &format);
Obj preset(int index);
QIcon sampleColor(QColor value);
void palette(QPushButton *button, std::function<void(QColor)> choose, std::function<void()> custom);
QColor rowColor(const Obj &style, int row);
QTextTableFormat formatted(QTextTableFormat format, const Obj &style);
void apply(QTextTable *table, const Obj &style);
Obj patch(int index, const Obj &style);
std::optional<Choice> dialog(QWidget *parent, QTextTable *table = nullptr);
} // namespace blueTable
