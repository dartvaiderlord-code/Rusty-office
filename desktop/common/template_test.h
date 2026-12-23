#pragma once
#include "office.h"

inline void checkTemplate(OfficeWindow &win) {
    QTemporaryDir tmp;
    if (!tmp.isValid())
        qFatal("Cannot create template directory");
    const bool word = qApp->applicationName().endsWith("Blue");
    const auto path = tmp.filePath(word ? "Копия.dotx" : "Копия.xltx");
    const auto out = tmp.filePath(word ? "Копия.docx" : "Копия.xlsx");
    if (!win.saveTemplate(path) || !win.openFile(path, true) || !win.saveFile(out))
        qFatal("Cannot use a template");
    Engine check;
    check.open(out, word ? "docx" : "xlsx");
    if (!win.openFile({}))
        qFatal("Cannot start an empty document");
    qInfo() << "Template export and instantiation OK";
    bool inspected = false;
    for (auto action : win.actions()) {
        if (action->text() != "Проверить совместимость…")
            continue;
        QTimer timer;
        QObject::connect(&timer, &QTimer::timeout, &win, [&] {
            auto dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget());
            if (!dialog || dialog->windowTitle() != "Проверка совместимости")
                return;
            timer.stop();
            auto list = dialog->findChild<QTreeWidget *>();
            inspected = list && list->columnCount() == 3;
            dialog->reject();
        });
        timer.start(20);
        action->trigger();
        break;
    }
    if (!inspected)
        qFatal("Compatibility dialog missing");
    QApplication::setActiveWindow(&win);
    qInfo() << "Compatibility inspection OK";
}
