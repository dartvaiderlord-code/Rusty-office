#pragma once
#include <QtCore>

namespace Red {
enum class Route { Word, Sheet, Text, Slides, Pdf, Djvu };
struct Format {
    QString ext, label, mime;
    Route route;
    bool enabled, quick;
    bool direct() const { return route == Route::Pdf || route == Route::Djvu; }
    bool quickOnly() const { return ext == "xlsm" || ext == "xltx" || ext == "xltm"; }
};
const QVector<Format> &formats();
const Format *formatOf(const QString &path);
QStringList defaults(bool quick = false);
QStringList filters(const QStringList &enabled);
bool updateTypes(const QStringList &enabled);
} // namespace Red
