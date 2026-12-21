#pragma once
#include "engine.h"
#include <QtGui>

constexpr int Rows = 1048576, Columns = 16384;
QString columnName(int column);
QString address(int r, int c);
QPoint position(QString input);
QJsonValue parseValue(QString text);
QString worksheetPath(const Package &zip, const QString &sheet);

struct Sheet {
    QString name;
    Obj layout;
    QVector<Obj> formats;
    QHash<quint64, int> ids;
    void read(Engine &engine, const QString &sheet);
    Obj format(int r, int c) const;
};

class Cells : public QAbstractTableModel {
    // At most 64 blocks of 48x12 values, even at the last worksheet cell.
    mutable QCache<quint64, Array> cache{64};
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
    bool setData(const QModelIndex &idx, const QVariant &value, int role) override;
    Obj cell(int r, int c) const;
    void invalidate();
};

Obj htmlCells(const QString &html, bool textOnly);
