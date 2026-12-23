#pragma once
#include "office.h"
#include "printing.h"
#include <QTest>

inline void checkPrintJob(const QTemporaryDir &tmp) {
    using namespace OfficePrint;
    if (normalizePages("7, 2–3, 1, 3-4", 7) != "1-4,7")
        qFatal("CUPS page normalization failed");
    for (auto bad : {"", "0", "7-2", "1,", "1-9", "2,cat", "123456789012345", "-1"}) {
        try {
            normalizePages(bad, 7);
            qFatal("Invalid page selection accepted");
        } catch (const QString &) {}
    }
    QString preferred;
    auto queues = printers("printer A is idle\nprinter B is idle\nsystem default destination: B\n", preferred);
    if (queues != QStringList{"A", "B"} || preferred != "B")
        qFatal("Printer discovery failed");
    const auto command = tmp.filePath("fake-lp");
    writeBytes(command, R"(#!/bin/sh
set -eu
for last in "$@"; do :; done
grep -q '^%PDF-' "$last"
printf '%s\n' "$@"
)");
    if (!QFile::setPermissions(command, QFile::ReadOwner | QFile::ExeOwner))
        qFatal("Cannot create fake print queue");
    const Job job{"B", "1-4,7", 2, "two-sided-long-edge", true};
    const QString title = "Пример $(false).docx";
    auto reply = submit(command, job, title, "%PDF-1.6\n").split('\n');
    auto file = reply.takeLast();
    if (reply != QStringList{"-d", "B", "-n", "2", "-t", title, "-P", "1-4,7",
                             "-o", "sides=two-sided-long-edge", "-o", "print-color-mode=monochrome", "--"}
        || !file.endsWith("/document.pdf") || QFile::exists(file))
        qFatal("Incorrect print job or leaked temporary PDF");
    try {
        submit(command, job, title, "not a PDF");
        qFatal("Invalid print data accepted");
    } catch (const QString &) {}
}

inline void checkVersionCopy(OfficeWindow &win, const QString &out, const QString &path) {
    Engine engine;
    auto entries = engine.versions(out);
    if (entries.isEmpty() || entries.first().toObject()["kind"] != "saved")
        qFatal("No saved version");
    QString id = entries.first().toObject()["id"].toString();
    auto copy = path + "." + QFileInfo(out).suffix();
    Engine::restoreCopy(out, id, copy);
    auto bytes = [](const QString &file) {
        QFile f(file);
        if (!f.open(QIODevice::ReadOnly))
            qFatal("Missing document");
        return f.readAll();
    };
    if (bytes(copy) != bytes(out))
        qFatal("Restored file differs from original");
    writeBytes(copy, "existing");
    try {
        Engine::restoreCopy(out, id, copy);
        qFatal("Restore overwrote another file");
    } catch (const QString &) {}
    if (bytes(copy) != "existing")
        qFatal("Existing document changed");
    auto menu = win.findChild<QMenu *>("recentDocuments");
    menu->aboutToShow();
    auto pin = menu->findChild<QAction *>("pinDocument");
    if (!pin)
        qFatal("Missing pin command");
    pin->trigger();
    menu->aboutToShow();
    if (!QSettings().value("recentPinned").toStringList().contains(out))
        qFatal("Document not pinned");
    menu->findChild<QAction *>("pinDocument")->trigger();
    if (QSettings().value("recentPinned").toStringList().contains(out))
        qFatal("Document still pinned");
    bool inspected = false;
    QTimer timer;
    QObject::connect(&timer, &QTimer::timeout, &win, [&] {
        auto dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget());
        if (!dialog || dialog->objectName() != "versionHistory")
            return;
        timer.stop();
        auto list = dialog->findChild<QTreeWidget *>();
        inspected = list && list->currentItem() && list->currentItem()->data(0, Qt::UserRole).toString() == id;
        dialog->reject();
    });
    timer.start(20);
    win.findChild<QAction *>("versions")->trigger();
    if (!inspected)
        qFatal("Missing history view");
    qInfo() << "Version history, pin and byte-exact recovery OK";
}

inline void checkWorkspace(OfficeWindow &win, bool word) {
    auto band = win.findChild<QWidget *>("band");
    auto tools = win.findChild<QStackedWidget *>("tools");
    auto fold = win.findChild<QToolButton *>("foldRibbon");
    auto focus = win.findChild<QToolButton *>("focusMode");
    auto zoom = win.findChild<QSlider *>();
    auto view = word ? static_cast<QAbstractScrollArea *>(win.findChild<QGraphicsView *>())
                     : static_cast<QAbstractScrollArea *>(win.findChild<QTableView *>());
    const bool start = fold->isChecked();
    fold->setChecked(true);
    focus->click();
    if (band->isVisible() || tools->isVisible() || !focus->isVisible())
        qFatal("Focus mode missing");
    focus->click();
    if (!band->isVisible() || tools->isVisible())
        qFatal("Lost ribbon state");
    fold->setChecked(start);
    if (!zoom || !view)
        qFatal("Missing viewport");
    int initial = zoom->value();
    QWheelEvent wheel(QPointF(5, 5), QPointF(5, 5), {}, QPoint(0, 120), Qt::NoButton,
                      Qt::ControlModifier, Qt::NoScrollPhase, false);
    QApplication::sendEvent(view->viewport(), &wheel);
    if (zoom->value() != initial + 10)
        qFatal("Ctrl+wheel failed");
    auto search = win.findChild<QLineEdit *>("search");
    search->setFocus();
    search->setText("100 %");
    QTest::keyClick(search, Qt::Key_Return);
    QTest::qWait(25);
    if (zoom->value() != initial || !search->text().isEmpty())
        qFatal("Command search failed");
    search->setFocus();
    search->setText("ABC");
    QTest::keyClick(search, Qt::Key_Escape);
    if (!search->text().isEmpty() || search->hasFocus())
        qFatal("Cannot exit command search");
    qInfo() << "Focus, ribbon, Ctrl+wheel and command search OK";
}
