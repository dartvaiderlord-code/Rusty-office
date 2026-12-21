#pragma once
#include <QtCore>

namespace NumberFormat {
QString display(double value, const QJsonObject &style, bool date1904);
QJsonValue parseInput(const QString &text, const QJsonObject &style, bool date1904);
}
