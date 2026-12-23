#pragma once
#include "workflow_test.h"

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
    checkVersionCopy(win, out, path);
    checkWorkspace(win, word);
    checkPrintJob(tmp);
    QByteArray png;
    QBuffer buffer(&png);
    buffer.open(QIODevice::WriteOnly);
    QImage page(240, 320, QImage::Format_RGB32);
    page.fill(Qt::white);
    page.save(&buffer, "PNG");
    QVector<int> pages;
    QTimer::singleShot(0, &win, [] {
        auto dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget());
        if (!dialog || dialog->objectName() != "printPreview")
            qFatal("Missing preview dialog");
        auto number = dialog->findChild<QSpinBox *>();
        number->setValue(2);
        dialog->findChild<QComboBox *>()->setCurrentIndex(1);
        number->setValue(1);
        dialog->reject();
    });
    win.previewPages(2, [&](int i) { pages << i; return png; }, [] {
        qFatal("Preview tried to print without consent");
        return QByteArray();
    });
    if (pages != QVector<int>{0, 1, 0})
        qFatal("Incorrect page navigation");
    qInfo() << "Preview and simulated CUPS job OK";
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
