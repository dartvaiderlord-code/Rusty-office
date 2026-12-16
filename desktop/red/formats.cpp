#include "formats.h"

namespace Red {
const QVector<Format> &formats() {
    static const QVector<Format> types = {
        {"pdf", "PDF", "application/pdf", Route::Pdf, true, false},
        {"docx", "Word", "application/vnd.openxmlformats-officedocument.wordprocessingml.document",
         Route::Word, true, false},
        {"doc", "Word 97–2003", "application/msword", Route::Word, true, false},
        {"docm", "Word", "application/vnd.ms-word.document.macroEnabled.12", Route::Word, true, false},
        {"dotx", "Шаблон Word", "application/vnd.openxmlformats-officedocument.wordprocessingml.template",
         Route::Word, true, false},
        {"dotm", "Шаблон Word", "application/vnd.ms-word.template.macroEnabled.12", Route::Word, true, false},
        {"xlsx", "Excel", "application/vnd.openxmlformats-officedocument.spreadsheetml.sheet", Route::Sheet,
         true, false},
        {"xls", "Excel 97–2003", "application/vnd.ms-excel", Route::Sheet, true, false},
        {"xlsm", "Excel", "application/vnd.ms-excel.sheet.macroEnabled.12", Route::Sheet, false, true},
        {"xltx", "Шаблон Excel", "application/vnd.openxmlformats-officedocument.spreadsheetml.template",
         Route::Sheet, false, true},
        {"xltm", "Шаблон Excel", "application/vnd.ms-excel.template.macroEnabled.12", Route::Sheet, false,
         true},
        {"rtf", "Форматированный текст", "application/rtf", Route::Text, false, true},
        {"odt", "OpenDocument", "application/vnd.oasis.opendocument.text", Route::Text, false, true},
        {"ods", "OpenDocument", "application/vnd.oasis.opendocument.spreadsheet", Route::Sheet, false, true},
        {"ppt", "PowerPoint 97–2003", "application/vnd.ms-powerpoint", Route::Slides, false, true},
        {"pptx", "PowerPoint", "application/vnd.openxmlformats-officedocument.presentationml.presentation",
         Route::Slides, false, true},
        {"djvu", "DjVu", "image/vnd.djvu;image/vnd.djvu+multipage", Route::Djvu, false, false},
        {"txt", "Текст", "text/plain", Route::Text, false, true},
        {"csv", "Таблица", "text/csv", Route::Sheet, false, true}};
    return types;
}

const Format *formatOf(const QString &path) {
    auto ext = QFileInfo(path).suffix().toLower();
    if (ext == "djv")
        ext = "djvu";
    for (const auto &type : formats())
        if (type.ext == ext)
            return &type;
    return nullptr;
}

QStringList defaults(bool quick) {
    QStringList names;
    for (const auto &type : formats())
        if (quick ? type.quick : type.enabled)
            names << type.ext;
    return names;
}

QStringList filters(const QStringList &enabled) {
    QStringList all, entries;
    for (const auto &type : formats()) {
        if (!enabled.contains(type.ext))
            continue;
        QStringList mask{"*." + type.ext, "*." + type.ext.toUpper()};
        if (type.ext == "djvu")
            mask << "*.djv" << "*.DJV";
        all << mask;
        entries << type.label + " (" + mask.join(' ') + ")";
    }
    entries.prepend("Все разрешённые форматы (" + all.join(' ') + ")");
    return entries;
}

// Mirror the selected types in "Open with" for this user. Never modify mimeapps.list
// or overwrite a launcher the user created independently.
bool updateTypes(const QStringList &enabled) {
    const QString name = "rusty-office-red.desktop";
    const auto dir = QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation) + "/applications";
    const auto path = dir + "/" + name;
    const QByteArray marker = "X-Red-Managed=true";
    QFile base("/usr/share/applications/" + name);
    if (!base.exists())
        return true; // running from the build tree
    if (QFileInfo(path).isSymLink())
        return false;
    QFile old(path);
    if (old.exists() && (!old.open(QIODevice::ReadOnly) || !old.read(65536).contains(marker)))
        return false;
    old.close();
    if (enabled == defaults()) {
        if (old.exists() && !old.remove())
            return false;
    } else {
        if (!base.open(QIODevice::ReadOnly) || !QDir().mkpath(dir))
            return false;
        auto lines = base.readAll().split('\n');
        QByteArray mime = "MimeType=";
        for (const auto &type : formats())
            if (enabled.contains(type.ext))
                mime += type.mime.toUtf8() + ";";
        for (auto &line : lines)
            if (line.startsWith("MimeType="))
                line = mime;
        lines.insert(lines.indexOf("[Desktop Entry]") + 1, marker);
        QSaveFile file(path);
        auto data = lines.join('\n');
        if (!file.open(QIODevice::WriteOnly) || file.write(data) != data.size() || !file.commit())
            return false;
    }
    if (QFileInfo("/usr/bin/update-desktop-database").isExecutable())
        QProcess::startDetached("/usr/bin/update-desktop-database", QStringList{dir});
    return true;
}
} // namespace Red
