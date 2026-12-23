#pragma once
#include <QtCore>

namespace OfficePrint {
struct Job {
    QString printer;
    QString pages;
    int copies = 1;
    QString sides;
    bool monochrome = false;
};
QString normalizePages(QString text, int total);
QStringList printers(const QByteArray &output, QString &preferred);
QStringList arguments(const Job &job, const QString &title, const QString &file);
QString submit(const QString &command, const Job &job, const QString &title, const QByteArray &pdf);
}
