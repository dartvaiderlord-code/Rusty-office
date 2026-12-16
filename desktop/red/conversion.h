#pragma once
#include "formats.h"
#include "quickdata.h"

namespace Red {
constexpr qint64 maxFile = 64LL << 20;
enum class Destination { Internal, System, Program };
struct Options {
    Destination destination = Destination::Internal;
    QString program;
    bool useCache = false;
    bool compatibleWord = false;
    bool legacyTrusted = false;
    bool skipWarnings = false;
    bool skipOfficeWarning = false;
    QStringList enabled = defaults();
    QStringList quick = defaults(true);
    bool fast(const Format &type) const {
        return type.quickOnly() ||
               (!type.direct() && destination == Destination::Internal && quick.contains(type.ext));
    }
    bool needsWarning(const Format &type, bool fast) const {
        if (skipWarnings || (!fast && skipOfficeWarning))
            return false;
        const auto &ext = type.ext;
        if (ext == "doc" || ext == "xls")
            return !legacyTrusted;
        return ext == "ppt" ||
               (!fast && (type.route == Route::Slides || ext == "rtf" || ext == "odt" || ext == "ods"));
    }
    static Options load();
    void save() const;
};

struct Result {
    QByteArray pdf;
    QString error;
    PreviewPtr preview;
    QString directFile;
    bool cached = false;
    bool office = false;
    qint64 milliseconds = 0;
};
bool legacy(const QString &path);
Result convert(const QString &path, const Options &options, bool refresh = false);
bool writePrivate(const QString &path, const QByteArray &bytes);
void clearCache();

} // namespace Red
