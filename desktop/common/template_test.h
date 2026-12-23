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
    QTimer pageTimer;
    QObject::connect(&pageTimer, &QTimer::timeout, &win, [&] {
        auto dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget());
        if (!dialog || dialog->objectName() != "pageSettings")
            return;
        pageTimer.stop();
        auto preset = dialog->findChild<QComboBox *>("marginPreset");
        auto unit = dialog->findChild<QComboBox *>("marginUnit");
        auto left = dialog->findChild<QDoubleSpinBox *>("margin_left");
        auto preview = dialog->findChild<QWidget *>("marginPreview");
        auto buttons = dialog->findChild<QDialogButtonBox *>();
        if (!preset || !unit || !left || !preview || !buttons)
            qFatal("Missing page settings controls");
        unit->setCurrentIndex(0);
        preset->setCurrentIndex(2);
        if (qAbs(left->value() - (word ? 12.7 : 6.35)) > .01)
            qFatal("Incorrect narrow margins");
        left->setValue(210);
        if (buttons->button(QDialogButtonBox::Ok)->isEnabled())
            qFatal("Margins outside page accepted");
        preview->repaint();
        preset->setCurrentIndex(1);
        unit->setCurrentIndex(1);
        // Start dragging immediately, before the next paint event.
        const auto scale = qMin((preview->width() - 32) / 210., (preview->height() - 32) / 297.);
        const auto x = (preview->width() - 210 * scale) / 2.;
        QPoint at(qRound(x + left->value() * 10 * scale), preview->height() / 2);
        QTest::mousePress(preview, Qt::LeftButton, Qt::NoModifier, at);
        QTest::mouseRelease(preview, Qt::LeftButton, Qt::NoModifier,
                            QPoint(qRound(x + 32 * scale), at.y()));
        if (qAbs(left->value() - 3.2) > .11 || preset->currentIndex() != 0)
            qFatal("Margin preview drag");
        left->setValue(3.2);
        if (!dialog->grab().save(word ? "blue-margins.png" : "green-margins.png"))
            qFatal("Page setup screenshot");
        if (word) {
            auto paper=dialog->findChild<QComboBox *>("paperChoice");
            paper->setCurrentIndex(paper->findData("custom"));
            dialog->findChild<QDoubleSpinBox *>("paper_width")->setValue(185);
            dialog->findChild<QDoubleSpinBox *>("paper_height")->setValue(255);
        }
        buttons->button(QDialogButtonBox::Ok)->click();
    });
    pageTimer.start(45);
    auto pageSetup = pageDialog(&win, {{"paper","a4"}}, !word);
    if (pageSetup["margins_mm"].toObject()["left"].toDouble() != 32)
        qFatal("Page setup units");
    if (word && (pageSetup.contains("paper") || paperSize(pageSetup)!=QSizeF(185,255)))
        qFatal("Custom paper");
    qInfo() << "Margin presets, units, validation and dragging OK";
    bool guideOk = false;
    QTimer guideTimer;
    QObject::connect(&guideTimer,&QTimer::timeout,&win,[&] {
        auto dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget());
        if (!dialog || dialog->objectName() != "shortcutGuide") return;
        guideTimer.stop();
        auto query = dialog->findChild<QLineEdit *>("keyQuery");
        auto list = dialog->findChild<QTreeWidget *>("keyResults");
        auto categories = dialog->findChild<QListWidget *>("keySections");
        auto star = dialog->findChild<QPushButton *>("toggleFavorite");
        if (!query || !list || !categories || !star || list->topLevelItemCount()<45)
            qFatal("Shortcut guide missing commands");
        categories->setCurrentRow(categories->count()-2);
        if (!dialog->grab().save(word ? "blue-keys.png" : "green-keys.png"))
            qFatal("Shortcut screenshot");
        categories->setCurrentRow(0);
        query->setText(word ? "АбЗаЦЫ вверх" : "ФУНКЦИЮ");
        if (list->topLevelItemCount()!=1) qFatal("Shortcut search by title");
        auto oldLabel=star->text();
        star->click();
        if (star->text()==oldLabel) qFatal("Shortcut pin failed");
        star->click();
        query->setText("Ctrl+Shift+S");
        if (list->topLevelItemCount()<1) qFatal("Shortcut search by key");
        query->setText("not-a-real-shortcut");
        if (list->topLevelItemCount()!=0 || star->isEnabled()) qFatal("Shortcut empty filter");
        guideOk=true;
        dialog->accept();
    });
    QApplication::setActiveWindow(&win);
    guideTimer.start(35);
    QTest::keyClick(&win,Qt::Key_F1);
    if (!guideOk) qFatal("F1 shortcut guide not opened");
    QApplication::setActiveWindow(&win);
    QTest::qWait(50);
    qInfo() << "F1 shortcut guide, section, search and favorites OK";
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
