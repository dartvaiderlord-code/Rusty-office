#include "engine.h"
#include <zip.h>
#include <QApplication>

QByteArray Engine::call(int op, const Obj &body) {
    return callBytes(op, QJsonDocument(body).toJson(QJsonDocument::Compact));
}

void Engine::openBytes(const QByteArray &document) { callBytes(RO_OPEN_BYTES, document); }

QByteArray Engine::callBytes(int op, const QByteArray &input) {
    int status =
        ro_call_v1(handle.get(), op, reinterpret_cast<const uint8_t *>(input.constData()), input.size());
    size_t size = 0;
    auto ptr = ro_output_v1(handle.get(), &size);
    if (size > INT_MAX)
        throw QString("Слишком большой ответ ядра.");
    QByteArray result(reinterpret_cast<const char *>(ptr), int(size));
    if (status == 2)
        throw QString("Файл изменён. Сохраните копию под другим именем.");
    if (status)
        throw QString::fromUtf8(result);
    return result;
}

QJsonValue Engine::request(const Obj &command) {
    auto json = QJsonDocument::fromJson(call(RO_REQUEST, command));
    if (!json.isObject())
        throw QString("Не удалось прочитать ответ ядра.");
    return json.object().value("result");
}

Obj Engine::file(const Obj &command) {
    auto json = QJsonDocument::fromJson(call(RO_FILE, command));
    if (!json.isObject())
        throw QString("Не удалось прочитать сведения о файле.");
    return json.object().value("result").toObject();
}

QByteArray Engine::output(const QString &format, int page) {
    Obj args{{"format", format}};
    if (format == "png") {
        args["page"] = page;
        args["dpi"] = 110;
    }
    return call(RO_EXPORT, args);
}

QStringList Engine::extensions(bool word) {
    return word ? QStringList{"docx", "docm", "dotx", "dotm", "doc"}
                : QStringList{"xlsx", "xlsm", "xltx", "xltm", "xls", "xlsb"};
}

bool Engine::requiresImport(const QString &path) {
    auto suffix = QFileInfo(path).suffix().toLower();
    return suffix == "doc" || suffix == "xls" || suffix == "xlsb";
}

Obj Engine::open(const QString &path, const QString &format, bool asTemplate) {
    bool word = format == "docx";
    if (path.isEmpty())
        return file(word ? Obj{{"op", "new_word"}}
                         : Obj{{"op", "new_excel"}, {"sheets", Array{"Лист1"}}});
    auto suffix = QFileInfo(path).suffix().toLower();
    if (!extensions(word).contains(suffix))
        throw QString("Выберите документ %1.").arg(word ? "Word" : "Excel");
    if (asTemplate) {
        const auto prefix = word ? QString("dot") : QString("xlt");
        if (suffix != prefix + 'x' && suffix != prefix + 'm')
            throw QString("Выберите шаблон документа.");
        auto result = file({{"op", "from_template"}, {"path", path}});
        if (result["format"].toString() != format.left(3) + suffix.right(1))
            throw QString("Тип нового документа не соответствует шаблону.");
        return result;
    }
    bool convert = requiresImport(path);
    auto result = file({{"op", convert ? "import_legacy" : "open"}, {"path", path}});
    if (result["format"].toString() != (convert ? format : suffix))
        throw QString("Расширение файла не соответствует его содержимому.");
    return result;
}

void Engine::save(const QString &path) { file({{"op", "save"}, {"path", path}}); }

Worker::Worker() {
    context->moveToThread(&thread);
    QObject::connect(&thread, &QThread::finished, context, &QObject::deleteLater);
    thread.setStackSize(16 << 20);
    thread.start();
    QMetaObject::invokeMethod(
        context, [this] { engine = std::make_unique<Engine>(); }, Qt::BlockingQueuedConnection);
}

Worker::~Worker() {
    QMetaObject::invokeMethod(context, [this] { engine.reset(); }, Qt::BlockingQueuedConnection);
    thread.quit();
    thread.wait();
}

void Worker::run(std::function<void(Engine &)> fn, bool repaint) {
    if (running)
        throw QString("Дождитесь завершения операции.");
    QScopedValueRollback<bool> guard(running, true);
    QSemaphore done;
    std::exception_ptr error;
    QMetaObject::invokeMethod(
        context,
        [&] {
            try {
                fn(*engine);
            } catch (...) {
                error = std::current_exception();
            }
            done.release();
        },
        Qt::QueuedConnection);
    // Short range reads during paint must never spin a nested event loop.
    if (!repaint)
        done.acquire();
    else if (!done.tryAcquire(1, 70)) {
        QApplication::setOverrideCursor(Qt::WaitCursor);
        do {
            QCoreApplication::processEvents(QEventLoop::ExcludeUserInputEvents, 10);
        } while (!done.tryAcquire(1, 15));
        QApplication::restoreOverrideCursor();
    }
    if (error)
        std::rethrow_exception(error);
}

Package::Package(QByteArray bytes) : data(std::move(bytes)) {
    auto source = zip_source_buffer_create(data.constData(), data.size(), 0, nullptr);
    if (source)
        archive = zip_open_from_source(source, ZIP_RDONLY, nullptr);
    if (!archive) {
        if (source)
            zip_source_free(source);
        throw QString("Повреждён пакет Office.");
    }
}
Package::~Package() { zip_discard(archive); }

QByteArray Package::part(const QString &path, int limit) const {
    zip_stat_t stat;
    zip_stat_init(&stat);
    if (zip_stat(archive, path.toUtf8(), 0, &stat) < 0)
        return {};
    if (stat.size > quint64(limit))
        throw QString("Слишком большая часть документа — %1").arg(path);
    auto stream = zip_fopen(archive, path.toUtf8(), 0);
    if (!stream)
        throw QString("Не читается часть документа — %1").arg(path);
    QByteArray result(int(stat.size), Qt::Uninitialized);
    auto size = zip_fread(stream, result.data(), stat.size);
    if (zip_fclose(stream) != 0 || size != result.size())
        throw QString("Ошибка чтения %1").arg(path);
    return result;
}

Array Engine::versions(const QString &path) {
    auto json = QJsonDocument::fromJson(call(RO_FILE, {{"op", "versions"}, {"path", path}}));
    if (!json.isArray())
        throw QString("Не удалось прочитать список версий.");
    return json.array();
}

void Engine::restoreCopy(const QString &source, const QString &id, const QString &target) {
    Engine copy;
    const auto details = copy.file({{"op", "recover"}, {"path", source}, {"id", id}});
    if (details["format"].toString() != QFileInfo(target).suffix().toLower())
        throw QString("Расширение файла не соответствует формату сохранённой версии.");
    // QTemporaryFile::rename refuses to replace an existing file. Keep the
    // selected recovery bytes separate from both the source and live session.
    QTemporaryFile file(QFileInfo(target).absolutePath() + "/.rusty-restore-XXXXXX");
    const auto data = copy.output("original");
    if (!file.open() || file.write(data) != data.size() || !file.flush())
        throw file.errorString();
    file.close();
    if (QFileInfo::exists(target) || !QFile::rename(file.fileName(), target))
        throw QString("Выберите новое имя в доступной для записи папке. Существующие файлы сохранены.");
    file.setAutoRemove(false);
}
