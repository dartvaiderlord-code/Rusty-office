#pragma once
#include <QtCore>
#include "rusty_office.h"
#include <memory>

using Obj = QJsonObject;
using Array = QJsonArray;

// An Engine and its borrowed response buffer never cross the worker boundary.
class Engine {
    std::unique_ptr<RoHandle, decltype(&ro_destroy_v1)> handle{ro_create_v1(), ro_destroy_v1};
    QByteArray call(int op, const Obj &body);
    QByteArray callBytes(int op, const QByteArray &input);

public:
    QJsonValue request(const Obj &command);
    Obj file(const Obj &command);
    Array versions(const QString &path);
    static void restoreCopy(const QString &source, const QString &id, const QString &target);
    QByteArray output(const QString &format, int page = 0);
    static QStringList extensions(bool word);
    static bool requiresImport(const QString &path);
    Obj open(const QString &path, const QString &format, bool asTemplate = false);
    void openBytes(const QByteArray &document);
    void save(const QString &path);
};

// Each window owns a dedicated thread, including creation and disposal of its handle.
class Worker {
    QThread thread;
    QObject *context = new QObject;
    std::unique_ptr<Engine> engine;
    bool running = false;

public:
    Worker();
    ~Worker();
    bool busy() const { return running; }
    void run(std::function<void(Engine &)> fn, bool repaint = true);
};

// Read only the metadata that isn't in the v1 JSON protocol. Never extract paths.
class Package {
    QByteArray data;
    struct zip *archive = nullptr;
    Q_DISABLE_COPY(Package)
public:
    explicit Package(QByteArray bytes);
    ~Package();
    QByteArray part(const QString &path, int limit = 32 << 20) const;
};
