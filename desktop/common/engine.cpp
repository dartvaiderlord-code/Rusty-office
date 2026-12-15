#include "engine.h"
#include <zip.h>
#include <QApplication>

QByteArray Engine::call(int op, const Obj &body) {
    auto input = QJsonDocument(body).toJson(QJsonDocument::Compact);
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

Obj Engine::open(const QString &path, const QString &format) {
    Obj result = path.isEmpty()
                     ? file(format == "docx" ? Obj{{"op", "new_word"}}
                                             : Obj{{"op", "new_excel"}, {"sheets", Array{"Лист1"}}})
                     : file({{"op", "open"}, {"path", path}});
    if (result["format"].toString() != format)
        throw QString("Выберите документ в формате %1.").arg(format.toUpper());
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
