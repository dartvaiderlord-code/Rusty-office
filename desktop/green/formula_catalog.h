#pragma once
#include <QtCore>

namespace Functions {
struct Spec {
    QString english, russian, category, description;
    QStringList parameters;
    int repeat;
    QString label(int index) const;
    QString synopsis(int active = -1, bool localized = true) const;
    QString help(int index) const;
    bool matches(const QString &query) const;
};
const QVector<Spec> &catalog();
const QHash<QString, QString> &translations();
const Spec *lookup(QString name);
QString normalized(QString name);
}
