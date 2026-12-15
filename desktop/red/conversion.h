#pragma once
#include <QtCore>

namespace Red {
constexpr qint64 maxFile = 64LL << 20;
enum class Destination { Internal, System, Program };
struct Options {
    Destination destination = Destination::Internal;
    QString program;
    bool useCache = false;
    bool compatibleWord = false;
    bool legacyTrusted = false;
    static Options load();
    void save() const;
};

struct Result {
    QByteArray pdf;
    QString error;
    bool cached = false;
    bool office = false;
    qint64 milliseconds = 0;
};
QStringList extensions();
bool legacy(const QString &path);
Result convert(const QString &path, const Options &options, bool refresh = false);
bool writePrivate(const QString &path, const QByteArray &bytes);
void clearCache();

} // namespace Red
