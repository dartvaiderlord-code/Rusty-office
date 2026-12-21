#pragma once
#include <QtWidgets>
#include <QTest>

inline void checkRibbonGeometry(QWidget &window) {
    auto stack = window.findChild<QStackedWidget *>("tools");
    if (!stack || !stack->currentWidget())
        qFatal("Missing tool ribbon");
    auto area = qobject_cast<QScrollArea *>(stack->currentWidget());
    if (!area)
        qFatal("Missing tool viewport");
    const auto original = window.size();
    for (int width : {850, 1240}) {
        window.resize(width, original.height());
        QTest::qWait(50);
        auto bar = area->horizontalScrollBar();
        qInfo() << "Ribbon geometry" << window.width() << area->viewport()->size() << bar->maximum();
        if (width == 1240 && bar->maximum() > 0)
            qFatal("Home commands are clipped at default width");
        if (area->verticalScrollBar()->maximum() > 0)
            qFatal("Ribbon captions are clipped");
        for (auto label : area->findChildren<QLabel *>("groupTitle")) {
            int bottom = label->mapTo(area->viewport(), QPoint(0, label->height())).y();
            if (bottom > area->viewport()->height())
                qFatal("Caption beneath the scrollbar");
        }
    }
    window.resize(original);
}
