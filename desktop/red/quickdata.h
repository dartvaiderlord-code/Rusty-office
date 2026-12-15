#pragma once
#include <QtCore>

namespace Red {
struct CellStyle {
    QString ink, fill, alignment;
    int number = 0;
    bool bold = false, italic = false, underline = false;
};
struct Cell {
    QString text;
    int style = 0;
};
struct Table {
    QString name;
    int rows = 0, columns = 0;
    QMap<quint64, Cell> values;
    QVector<CellStyle> styles;
    QHash<int, int> widths;
    static quint64 key(int row, int column) { return (quint64(row) << 16) | unsigned(column); }
    QString at(int row, int column) const { return values.value(key(row, column)).text; }
};
struct Preview {
    QString text;
    QVector<Table> sheets;
    int cells = 0;
    void put(int row, int col, const QString &value, int style = 0);
    void addSheet(QString name);
};
using PreviewPtr = std::shared_ptr<Preview>;
QString readBinarySlides(const QByteArray &bytes);
PreviewPtr readQuick(const QString &ext, const QByteArray &bytes);
} // namespace Red
