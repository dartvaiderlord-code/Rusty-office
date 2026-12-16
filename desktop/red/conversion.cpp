#include "conversion.h"
#include "rusty_office.h"

#include <sys/stat.h>
#include <unistd.h>
#include <memory>
#include <QTextDocument>
#include <QPdfWriter>

namespace Red {
Options Options::load() {
    QSettings settings;
    Options o;
    o.destination = Destination(qBound(0, settings.value("destination", 0).toInt(), 2));
    o.program = settings.value("viewer").toString();
    o.useCache = settings.value("cache", false).toBool();
    o.compatibleWord = settings.value("compatibleWord", false).toBool();
    o.legacyTrusted = settings.value("legacyTrusted", false).toBool();
    o.skipWarnings = settings.value("skipOpenWarnings", false).toBool();
    o.skipOfficeWarning = settings.value("skipOfficeWarning", false).toBool();
    o.enabled = settings.value("formats/enabled", defaults()).toStringList();
    o.quick = settings.value("formats/quick", defaults(true)).toStringList();
    // 0.3 and 0.4 saved both lists even when the user only changed unrelated preferences.
    // Replace only the exact old preset. A later explicit choice of that preset must stick.
    if (!settings.contains("formats/version") && settings.contains("formats/enabled")) {
        const QStringList previousTypes{"pdf",  "docx", "doc",  "docm", "dotx", "dotm",
                                        "xlsx", "xls",  "xlsm", "xltx", "xltm"};
        const QStringList previousQuick{"doc", "xlsx", "xls", "xlsm", "xltx", "xltm", "rtf",
                                        "odt", "ods",  "ppt", "pptx", "txt",  "csv"};
        if (o.enabled == previousTypes && o.quick == previousQuick) {
            o.enabled = defaults();
            o.quick = defaults(true);
            settings.remove("formats/enabled");
            settings.remove("formats/quick");
        }
        settings.setValue("formats/version", 2);
    }
    if (o.enabled.isEmpty())
        o.enabled = defaults();
    return o;
}
void Options::save() const {
    QSettings settings;
    settings.setValue("destination", int(destination));
    settings.setValue("viewer", program);
    settings.setValue("cache", useCache);
    settings.setValue("compatibleWord", compatibleWord);
    settings.setValue("legacyTrusted", legacyTrusted);
    settings.setValue("skipOpenWarnings", skipWarnings);
    settings.setValue("skipOfficeWarning", skipOfficeWarning);
    settings.setValue("formats/version", 2);
    settings.setValue("formats/enabled", enabled);
    settings.setValue("formats/quick", quick);
}
bool legacy(const QString &path) {
    auto ext = QFileInfo(path).suffix().toLower();
    return ext == "doc" || ext == "xls";
}

bool writePrivate(const QString &path, const QByteArray &bytes) {
    QSaveFile file(path);
    return file.open(QIODevice::WriteOnly) && file.setPermissions(QFile::ReadOwner | QFile::WriteOwner) &&
           file.write(bytes) == bytes.size() && file.commit();
}

namespace {
QByteArray readLimited(const QString &path, qint64 max = maxFile) {
    QFile file(path);
    if (!QFileInfo(file).isFile() || !file.open(QFile::ReadOnly))
        throw QString("Не удалось открыть файл. Проверьте путь и права доступа.");
    if (file.size() > max)
        throw QString("Размер файла превышает ограничение в 64 МиБ.");
    auto data = file.read(max + 1);
    if (file.error() != QFile::NoError || data.size() > max || !file.atEnd())
        throw QString("Не удалось прочитать файл целиком.");
    if (data.isEmpty())
        throw QString("Этот файл пуст.");
    return data;
}

QByteArray digest(const QByteArray &bytes) {
    return QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex();
}

QString storage() {
    QString root = QStandardPaths::writableLocation(QStandardPaths::CacheLocation);
    if (root.isEmpty())
        return {};
    auto dir = root + "/pdf";
    if (!QDir().mkpath(dir))
        return {};
    struct stat s{};
    auto path = QFile::encodeName(dir);
    if (::lstat(path.constData(), &s) != 0 || !S_ISDIR(s.st_mode) || s.st_uid != ::geteuid())
        return {};
    if ((s.st_mode & 077) != 0 && ::chmod(path.constData(), 0700) != 0)
        return {};
    return dir;
}

// Only delete files created by Red. Never follow links outside the cache.
void prune(bool all = false) {
    auto dir = storage();
    if (dir.isEmpty())
        return;
    static const QRegularExpression names("^[0-9a-f]{64}\\.pdf$");
    qint64 bytes = 0;
    auto cutoff = QDateTime::currentDateTimeUtc().addDays(-7);
    for (const auto &file : QDir(dir).entryInfoList({"*.pdf"}, QDir::Files | QDir::NoSymLinks, QDir::Time)) {
        if (!names.match(file.fileName()).hasMatch())
            continue;
        bytes += file.size();
        if (all || file.lastModified() < cutoff || bytes > 256LL * 1024 * 1024) {
            QFile::remove(file.filePath());
            QFile::remove(file.filePath() + ".sha256");
        }
    }
}

QString cacheKey(const QByteArray &bytes, const QString &ext, bool office) {
    QCryptographicHash hash(QCryptographicHash::Sha256);
    hash.addData("Red/PDF/v2/c5e37c84b7abd5f8817886c09db7e693b88ceed8/");
    hash.addData(ext.toLatin1());
    hash.addData(office ? "/office/" : "/native/");
    if (office || ext == "doc") {
        for (auto path :
             {"/usr/bin/soffice", "/usr/bin/libreoffice", "/usr/lib64/LibreOffice-still/program/soffice.bin",
              "/usr/lib64/LibreOffice/program/soffice.bin"}) {
            QFileInfo tool(path);
            hash.addData(QByteArray::number(tool.lastModified().toMSecsSinceEpoch()));
        }
    }
    hash.addData(bytes);
    return QString::fromLatin1(hash.result().toHex());
}
QByteArray cachedPdf(const QString &path) {
    if (path.isEmpty() || !QFile::exists(path) || QFileInfo(path).isSymLink())
        return {};
    try {
        auto pdf = readLimited(path);
        if (!pdf.startsWith("%PDF-") || digest(pdf) != readLimited(path + ".sha256", 64))
            return {};
        QFile file(path);
        if (file.open(QIODevice::ReadOnly))
            file.setFileTime(QDateTime::currentDateTimeUtc(), QFile::FileModificationTime);
        return pdf;
    } catch (const QString &) {
        return {};
    }
}

// The standalone RPM installs a private, byte-identical alpha.7 library next
// to the executable. No system librusty_office lookup, even with Blue installed.
// Resolve it only on a cache miss. The handle never leaves this worker thread.
class Kernel {
    QLibrary library{QCoreApplication::applicationDirPath() + "/librusty_office.so"};
    template <class T> T get(const char *name) {
        auto fn = reinterpret_cast<T>(library.resolve(name));
        if (!fn)
            throw QString("Не найдено ядро Rusty Office alpha.7. Переустановите Red.");
        return fn;
    }
    decltype(&ro_create_v1) create = get<decltype(&ro_create_v1)>("ro_create_v1");
    decltype(&ro_destroy_v1) destroy = get<decltype(&ro_destroy_v1)>("ro_destroy_v1");
    decltype(&ro_call_v1) invoke = get<decltype(&ro_call_v1)>("ro_call_v1");
    decltype(&ro_output_v1) output = get<decltype(&ro_output_v1)>("ro_output_v1");
    std::unique_ptr<RoHandle, decltype(&ro_destroy_v1)> handle{create(), destroy};

    QByteArray call(int op, const QByteArray &input) {
        int status =
            invoke(handle.get(), op, reinterpret_cast<const uint8_t *>(input.constData()), input.size());
        size_t length = 0;
        auto data = output(handle.get(), &length);
        if (length > maxFile)
            throw QString("PDF больше 64 МиБ.");
        QByteArray result(reinterpret_cast<const char *>(data), int(length));
        if (status != 0) {
            if (result.contains("active content") || result.contains("externally linked"))
                throw QString("Ядро отклонило активное содержимое или внешнее подключение.");
            if (result.contains("soffice") || result.contains("libreoffice") ||
                result.contains("LibreOffice"))
                throw QString("LibreOffice не смог подготовить PDF. Проверьте установку LibreOffice и "
                              "доступность документа.");
            throw QString("Не удалось преобразовать документ.\n%1").arg(QString::fromUtf8(result.left(350)));
        }
        return result;
    }

public:
    PreviewPtr plainText(const QByteArray &bytes) {
        call(RO_OPEN_BYTES, bytes);
        auto p = std::make_shared<Preview>();
        p->text = QString::fromUtf8(call(RO_EXPORT, R"({"format":"txt"})"));
        if (p->text.trimmed().isEmpty() || p->text.size() > 8 << 20)
            throw QString("Нет доступного текста. Выберите печатный вид.");
        return p;
    }
    QByteArray exportPdf(const QByteArray &bytes, bool office) {
        call(RO_OPEN_BYTES, bytes);
        if (office)
            call(RO_FILE, R"({"op":"configure_rendering","settings":{"engine":"libreoffice"}})");
        auto pdf = call(RO_EXPORT, R"({"format":"pdf"})");
        if (!pdf.startsWith("%PDF-"))
            throw QString("Ядро не вернуло корректный PDF.");
        return pdf;
    }
};

// The kernel reads OOXML. For trusted Office 97–2003 inputs, convert a private
// copy to OOXML first. PDF creation still goes through RO_EXPORT.
QByteArray officeConvert(const QByteArray &bytes, const QString &ext, const QString &output) {
    if ((ext == "doc" || ext == "xls" || ext == "ppt") &&
        !bytes.startsWith(QByteArray::fromHex("d0cf11e0a1b11ae1")))
        throw QString("Ожидался двоичный файл Office 97–2003.");
    QTemporaryDir temp(QDir::tempPath() + "/red-import-XXXXXX");
    auto profile = temp.filePath("profile");
    auto input = temp.filePath("source." + ext);
    QByteArray macroPolicy = R"xml(<?xml version="1.0" encoding="UTF-8"?>
<oor:items xmlns:oor="http://openoffice.org/2001/registry">
<item oor:path="/org.openoffice.Office.Common/Security/Scripting">
<prop oor:name="MacroSecurityLevel" oor:op="fuse"><value>3</value></prop>
<prop oor:name="DisableMacrosExecution" oor:op="fuse"><value>true</value></prop>
</item></oor:items>)xml";
    if (!temp.isValid() || !QDir().mkpath(profile + "/user") || !writePrivate(input, bytes) ||
        !writePrivate(profile + "/user/registrymodifications.xcu", macroPolicy))
        throw QString("Не удалось создать временную копию.");
    QProcess process;
    process.setStandardOutputFile(QProcess::nullDevice());
    process.setStandardErrorFile(QProcess::nullDevice());
    process.setStandardInputFile(QProcess::nullDevice());
    process.start("/usr/bin/libreoffice",
                  {"-env:UserInstallation=" + QUrl::fromLocalFile(profile).toString(QUrl::FullyEncoded),
                   "--headless", "--nologo", "--norestore", "--nodefault", "--convert-to", output, "--outdir",
                   temp.path(), input});
    auto dest = temp.filePath("source." + output);
    if (!process.waitForStarted() || !process.waitForFinished(120000) ||
        process.exitStatus() != QProcess::NormalExit || process.exitCode() != 0 ||
        !QFileInfo(dest).isFile()) {
        process.kill();
        process.waitForFinished(2000);
        throw QString("Не удалось преобразовать документ. Проверьте файл и установленный LibreOffice.");
    }
    return readLimited(dest);
}

// Plain text and CSV stay local and never go through a spreadsheet formula interpreter.
QByteArray plainPdf(const QString &ext, const QByteArray &bytes) {
    auto p = readQuick(ext, bytes);
    QString text = p->text;
    if (!p->sheets.isEmpty()) {
        const auto &sheet = p->sheets.first();
        if (qint64(sheet.rows) * sheet.columns > 1000000)
            throw QString("Таблица слишком велика для печати.");
        for (int r = 0; r < sheet.rows; ++r) {
            for (int c = 0; c < sheet.columns; ++c) {
                if (c)
                    text += '\t';
                text += sheet.at(r, c);
            }
            text += '\n';
        }
    }
    if (text.size() > 8 << 20)
        throw QString("Слишком большой объём текста для печати.");
    QBuffer buffer;
    buffer.open(QIODevice::WriteOnly);
    {
        QPdfWriter writer(&buffer);
        writer.setResolution(96);
        writer.setPageSize(QPageSize(QPageSize::A4));
        QTextDocument doc;
        doc.setDefaultFont(QFont("Liberation Sans", 11));
        doc.setPlainText(text);
        doc.print(&writer);
    }
    return buffer.data();
}
} // namespace

Result convert(const QString &path, const Options &options, bool refresh) {
    QElapsedTimer timer;
    timer.start();
    Result result;
    try {
        const auto type = formatOf(path);
        if (!type)
            throw QString("Формат файла не поддерживается.");
        const auto ext = type->ext;
        if (!options.enabled.contains(ext))
            throw QString("Формат %1 отключён. Включите его в настройках на вкладке «Форматы».")
                .arg(ext.toUpper());
        if (legacy(path) && !options.legacyTrusted && !options.skipWarnings)
            throw QString("Для DOC и XLS необходимо подтвердить импорт.");
        if (type->direct()) {
            QFileInfo info(path);
            if (!info.isFile() || !info.isReadable() || info.size() == 0)
                throw QString("Проверьте размер файла и права доступа.");
            result.directFile = info.absoluteFilePath();
            result.milliseconds = timer.elapsed();
            return result;
        }
        auto bytes = readLimited(path);
        const bool word = type->route == Route::Word && ext != "doc";
        if (options.fast(*type)) {
            result.preview = word ? Kernel().plainText(bytes) : readQuick(ext, bytes);
            result.milliseconds = timer.elapsed();
            return result;
        }
        result.office = ext == "xlsx" || ext == "xls" ||
                        ((ext == "docx" || ext == "doc") && options.compatibleWord) ||
                        (type->route == Route::Slides || ext == "rtf" || ext == "odt" || ext == "ods");
        // The default keeps just the last PDF in this window's conversion thread.
        // Neither the cache directory nor a PDF file is created in this mode.
        static thread_local QString lastKey;
        static thread_local QByteArray lastPdf;
        auto key = cacheKey(bytes, ext, result.office);
        if (options.useCache)
            prune();
        auto dir = options.useCache ? storage() : QString();
        auto cache = dir.isEmpty() ? QString() : dir + "/" + key + ".pdf";
        if (!refresh)
            result.pdf = (!options.useCache && lastKey == key) ? lastPdf : cachedPdf(cache);
        result.cached = !result.pdf.isEmpty();
        if (!result.cached) {
            if (legacy(path))
                bytes = officeConvert(bytes, ext, ext == "xls" ? "xlsx" : "docx");
            if (word || ext == "xlsx" || legacy(path))
                result.pdf = Kernel().exportPdf(bytes, result.office);
            else if (ext == "txt" || ext == "csv")
                result.pdf = plainPdf(ext, bytes);
            else
                result.pdf = officeConvert(bytes, ext, "pdf");
            if (!result.pdf.startsWith("%PDF-") || result.pdf.size() > maxFile)
                throw QString("Не удалось сформировать PDF в пределах 64 МиБ.");
            if (!cache.isEmpty() && writePrivate(cache, result.pdf)) {
                writePrivate(cache + ".sha256", digest(result.pdf));
                prune();
            }
        }
        lastKey = key;
        lastPdf = options.useCache ? QByteArray() : result.pdf;
    } catch (const QString &message) {
        result.error = message;
    } catch (const std::exception &) {
        result.error = "Недостаточно ресурсов для открытия документа.";
    }
    result.milliseconds = timer.elapsed();
    return result;
}

void clearCache() { prune(true); }

} // namespace Red
