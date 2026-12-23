#pragma once
#include <QtWidgets>

namespace OfficeColors {
inline QIcon sampleColor(QColor value) {
    QPixmap chip(18, 18);
    chip.fill(value);
    QPainter painter(&chip);
    painter.setPen(QColor("#8693A2"));
    painter.drawRect(0, 0, 17, 17);
    painter.end();
    return QIcon(chip);
}

inline QMenu *palette(QWidget *button, std::function<void(QColor)> choose, std::function<void()> custom) {
    auto menu = new QMenu(button);
    auto panel = new QWidget;
    auto layout = new QGridLayout(panel);
    layout->setSpacing(1);
    layout->addWidget(new QLabel("Цвета темы"), 0, 0, 1, 10);
    auto add = [&](QColor shade, int r, int c) {
        auto chip = new QToolButton;
        auto name = shade.name().toUpper();
        chip->setToolTip(name);
        chip->setAccessibleName(name);
        chip->setIcon(sampleColor(shade));
        chip->setAutoRaise(true);
        chip->setFixedSize(23, 23);
        layout->addWidget(chip, r, c);
        QObject::connect(chip, &QToolButton::clicked, menu, [menu, choose, shade] {
            menu->hide();
            choose(shade);
        });
    };
    const QVector<QColor> theme{"#FFFFFF", "#1D2D40", "#3567A5", "#0B838B", "#398453",
                                "#CA852C", "#BC553D", "#9E4778", "#7655AC", "#63748C"};
    for (int col = 0; col < theme.size(); ++col) {
        auto base = theme[col];
        add(base, 1, col);
        for (int row = 0; row < 4; ++row) {
            const double level = 0.1 + row * .16;
            auto shade = [&](int v) { return qRound(255 - (255 - v) * level); };
            auto tint = QColor(shade(base.red()), shade(base.green()), shade(base.blue()));
            add(col ? tint : base.darker(110 + row * 15), row + 2, col);
        }
    }
    layout->addWidget(new QLabel("Стандартные цвета"), 6, 0, 1, 10);
    const QVector<QColor> standard{"#B80000", "#FF0000", "#FFC000", "#FFFF00", "#92D050",
                                   "#00B050", "#00B0F0", "#0070C0", "#002060", "#7030A0"};
    for (int col = 0; col < standard.size(); ++col)
        add(standard[col], 7, col);
    auto item = new QWidgetAction(menu);
    item->setDefaultWidget(panel);
    menu->addAction(item);
    menu->addSeparator();
    menu->addAction("Другие цвета…", menu, custom);
    return menu;
}

inline QMenu *install(QToolButton *button, std::function<void(QColor)> choose, std::function<void()> custom) {
    auto menu = palette(button, choose, custom);
    button->setPopupMode(QToolButton::InstantPopup);
    button->setMenu(menu);
    return menu;
}
} // namespace OfficeColors
