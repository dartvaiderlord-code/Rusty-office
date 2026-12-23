#pragma once
#include "engine.h"
#include "conditional.h"
#include "borders.h"
#include "excel_tables.h"
#include "validation.h"
#include <QtGui>

constexpr int Rows = 1048576, Columns = 16384;
QString columnName(int column);
QString address(int r, int c);
QPoint position(QString input);
QJsonValue parseValue(QString text);
QString worksheetPath(const Package &zip, const QString &sheet);

struct SheetImage {
    Obj data;
    QImage image;
};

struct Sheet {
    QVector<SheetImage> pictures;
    bool incompletePictures = false;
    void readPictures(Engine &engine, const Package &zip);
    QString name;
    Obj layout;
    QVector<Obj> formats;
    QSet<int> explicitInk;
    QHash<quint64, int> ids;
    QString styleDigest;
    QHash<int, int> rowStyles;
    QVector<int> columnStyles;
    QVector<Borders::Cell> borders;
    ExcelTables::Collection tables;
    Obj displayedFormat(int row, int column) const;
    Borders::Cell displayedBorder(int row, int column) const;
    int styleId(int row, int column) const;
    const Borders::Cell &border(int row, int column) const;
    ConditionalFormats conditions;
    ValidationLists lists;
    void read(Engine &engine, const QString &sheet);
    void refreshScales(Engine &engine);
    Obj format(int r, int c) const;
    Obj stylePreset(int r, int c) const;
};

class Cells : public QAbstractTableModel {
    // At most 64 blocks of 48x12 values, even at the last worksheet cell.
    mutable QCache<quint64, Array> cache{64};
    mutable QCache<quint64, Obj> conditionalCache{2048};
    Worker &worker;
    mutable bool readError = false;

public:
    explicit Cells(Worker &worker, QObject *parent) : QAbstractTableModel(parent), worker(worker) {}
    Sheet sheet;
    bool locked = false;
    bool showFormulas = false;
    int zoom = 100;
    std::function<bool(int, int, Array)> write;
    std::function<void(QString)> report;
    int rowCount(const QModelIndex &p = {}) const override { return p.isValid() ? 0 : Rows; }
    int columnCount(const QModelIndex &p = {}) const override { return p.isValid() ? 0 : Columns; }
    QVariant headerData(int section, Qt::Orientation orientation, int role) const override;
    QVariant data(const QModelIndex &idx, int role) const override;
    Qt::ItemFlags flags(const QModelIndex &idx) const override;
    QJsonValue inputValue(const QModelIndex &idx, const QString &text) const;
    static QFont displayFont(const Obj &style, int zoom);
    bool setData(const QModelIndex &idx, const QVariant &value, int role) override;
    Obj cell(int r, int c) const;
    void invalidate();
    Array choices(const QModelIndex &index) const {
        return sheet.lists.choices(worker, index.row(), index.column());
    }
};

Obj htmlCells(const QString &html, bool textOnly, bool omitFormatting = false);
