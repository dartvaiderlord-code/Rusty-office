#include "border_dialog.h"
#include <algorithm>
#include <cmath>

namespace Borders {
QString title(Preset preset) {
    switch (preset) {
    case Below: return "Нижняя граница";
    case Above: return "Верхняя граница";
    case Before: return "Левая граница";
    case After: return "Правая граница";
    case Clear: return "Нет границ";
    case Outline: return "Внешние границы";
    case Interior: return "Внутренние границы";
    case GridLines: return "Все границы";
    case BoldOutline: return "Толстая внешняя граница";
    case BoldBelow: return "Толстая нижняя граница";
    case DoubleBelow: return "Двойная нижняя граница";
    case AboveBelow: return "Верхняя и нижняя границы";
    case AboveDoubleBelow: return "Верхняя и двойная нижняя";
    }
    return {};
}

bool Patch::empty() const {
    return std::none_of(touched.begin(), touched.end(), [](bool value) { return value; });
}

Obj Patch::sides(QSize size) const {
    Obj result;
    for (int i = 0; i < EdgeCount; ++i) {
        if (!touched[i] || (i == InsideH && size.height() < 2) || (i == InsideV && size.width() < 2))
            continue;
        result.insert(key(Edge(i)), lines[i].json());
    }
    return result;
}

Patch preset(Preset option, Line pen) {
    Patch patch;
    switch (option) {
    case Clear:
        for (int i = 0; i < EdgeCount; ++i)
            patch.set(Edge(i), {});
        break;
    case Outline:
    case GridLines:
    case BoldOutline:
    case Interior:
        if (option != Interior) {
            for (auto edge : {Left, Top, Right, Bottom})
                patch.set(edge, option == BoldOutline ? Line{Thick, pen.ink} : pen);
        }
        if (option == GridLines || option == Interior) {
            patch.set(InsideH, pen);
            patch.set(InsideV, pen);
        }
        break;
    case Below: patch.set(Bottom, pen); break;
    case Above: patch.set(Top, pen); break;
    case Before: patch.set(Left, pen); break;
    case After: patch.set(Right, pen); break;
    case BoldBelow: patch.set(Bottom, {Thick, pen.ink}); break;
    case DoubleBelow: patch.set(Bottom, {Double, pen.ink}); break;
    case AboveBelow:
    case AboveDoubleBelow:
        patch.set(Top, pen);
        patch.set(Bottom, option == AboveDoubleBelow ? Line{Double, pen.ink} : pen);
        break;
    }
    return patch;
}

namespace {
QLineF sideOf(QRect box, Edge side) {
    switch (side) {
    case Left: return {box.topLeft(), box.bottomLeft()};
    case Right: return {box.topRight(), box.bottomRight()};
    case Top: return {box.topLeft(), box.topRight()};
    case Bottom: return {box.bottomLeft(), box.bottomRight()};
    case InsideH: return {QPoint(box.left(), box.center().y()), QPoint(box.right(), box.center().y())};
    case InsideV: return {QPoint(box.center().x(), box.top()), QPoint(box.center().x(), box.bottom())};
    case Up: return {box.bottomLeft(), box.topRight()};
    case Down: return {box.topLeft(), box.bottomRight()};
    default: return {};
    }
}

QIcon sample(Line line) {
    QPixmap art(74, 16);
    // White rules are often used over colored table headers.
    art.fill(line && qGray(line.ink) > 208 ? QColor("#60758A") : QColor(Qt::transparent));
    QPainter painter(&art);
    draw(painter, QLineF(3, 8, 71, 8), line);
    return QIcon(art);
}

QLabel *heading(const QString &text) {
    auto title = new QLabel(text);
    title->setStyleSheet("font-weight:bold; color:#264052;");
    return title;
}
}

QIcon icon(const Patch &pattern, int size) {
    QPixmap art(size, size);
    art.fill(Qt::transparent);
    QPainter painter(&art);
    const auto box = art.rect().adjusted(2, 2, -2, -2);
    painter.setPen(QPen(QColor("#A0B2BD"), 1, Qt::DotLine));
    for (Edge edge : {Left, Top, Right, Bottom, InsideH, InsideV})
        painter.drawLine(sideOf(box, edge));
    for (int i = 0; i < EdgeCount; ++i)
        if (pattern.touched[i])
            draw(painter, sideOf(box, Edge(i)), pattern.lines[i]);
    return QIcon(art);
}

Preview::Preview(const Summary &summary) : original(summary) {
    setObjectName("borderPreview");
    setAccessibleName("Образец границ");
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    setMinimumSize(318, 184);
    setMouseTracking(true);
}

QRect Preview::frame() const { return rect().adjusted(17, 15, -17, -15); }

QVector<QLineF> Preview::segments(Edge side) const {
    if (!original.enabled(side))
        return {};
    const auto box = frame();
    if (side != Up && side != Down)
        return {sideOf(box, side)};
    QVector<QLineF> lines;
    for (int r = 0; r <= int(original.rows); ++r)
        for (int c = 0; c <= int(original.columns); ++c) {
            auto cell = box;
            if (original.rows)
                r ? cell.setTop(box.center().y()) : cell.setBottom(box.center().y());
            if (original.columns)
                c ? cell.setLeft(box.center().x()) : cell.setRight(box.center().x());
            lines.append(sideOf(cell, side));
        }
    return lines;
}

Edge Preview::hit(QPoint point) const {
    Edge best = EdgeCount;
    double distance = 10.;
    for (auto edge : {Left, Top, Right, Bottom, InsideH, InsideV, Up, Down}) {
        for (const auto &line : segments(edge)) {
            const QPointF d = line.p2() - line.p1();
            const auto t = qBound(0., QPointF::dotProduct(point - line.p1(), d) / QPointF::dotProduct(d, d), 1.);
            const double delta = QLineF(point, line.pointAt(t)).length();
            if (delta < distance) {
                best = edge;
                distance = delta;
            }
        }
        if (edge == InsideV && best != EdgeCount)
            return best;
    }
    return best;
}

Line Preview::current(Edge side) const {
    return changes.touched[side] ? changes.lines[side] : original.lines[side];
}

bool Preview::mixed(Edge side) const { return original.mixed[side] && !changes.touched[side]; }

void Preview::change(Edge side, Line target) {
    if (!original.enabled(side))
        return;
    changes.lines[side] = target;
    changes.touched[side] = original.mixed[side] || original.lines[side] != target;
}

void Preview::toggle(Edge side) {
    const auto target = !mixed(side) && current(side) == pen ? Line{} : pen;
    change(side, target);
    if (target && (side == Up || side == Down)) {
        const auto other = side == Up ? Down : Up;
        // OOXML stores one line style for both diagonal directions.
        if (!mixed(other) && current(other))
            change(other, target);
    }
    update();
    changed();
}

void Preview::apply(Preset option) {
    const auto patch = preset(option, pen);
    for (int i = 0; i < EdgeCount; ++i)
        if (patch.touched[i])
            change(Edge(i), patch.lines[i]);
    update();
    changed();
}

void Preview::paintEvent(QPaintEvent *) {
    QPainter p(this);
    bool light = pen && qGray(pen.ink) > 208;
    for (int i = 0; i < EdgeCount; ++i) {
        const auto line = current(Edge(i));
        light |= line && qGray(line.ink) > 208;
    }
    p.setPen(QColor("#C4D0DC"));
    p.setBrush(light ? QColor("#60758A") : QColor(Qt::white));
    p.drawRoundedRect(rect().adjusted(0, 0, -1, -1), 5, 5);
    const auto box = frame();
    p.setPen(light ? QColor("#E8F0F6") : QColor("#718397"));
    for (int i = 0; i <= int(original.rows); ++i)
        for (int j = 0; j <= int(original.columns); ++j) {
            const auto w = box.width() / (1 + int(original.columns));
            const auto h = box.height() / (1 + int(original.rows));
            p.drawText(QRect(box.left() + j * w, box.top() + i * h, w, h), Qt::AlignCenter, "Текст");
        }
    for (auto edge : {Up, Down, InsideH, InsideV, Left, Right, Top, Bottom}) {
        for (auto line : segments(edge)) {
            const auto border = current(edge);
            if (edge == hovering) {
                const bool erase = !pen || (border == pen && !mixed(edge));
                p.setPen(QPen(erase ? QColor("#FBE2E1") : QColor("#D4EFE5"), 8, Qt::SolidLine, Qt::RoundCap));
                p.drawLine(line);
                draw(p, line, erase ? Line{Dotted, qRgb(176, 65, 53)} : pen);
            } else if (mixed(edge))
                draw(p, line, {MediumDashed, qRgb(143, 157, 168)});
            else if (border)
                draw(p, line, border);
            else if (edge != Up && edge != Down)
                draw(p, line, {Dotted, qRgb(184, 197, 209)});
        }
    }
}

void Preview::mousePressEvent(QMouseEvent *event) {
    auto edge = hit(event->pos());
    if (edge != EdgeCount && event->button() == Qt::LeftButton) {
        hovering = EdgeCount;
        toggle(edge);
    }
}

void Preview::mouseMoveEvent(QMouseEvent *event) {
    const auto edge = hit(event->pos());
    if (edge != hovering) {
        hovering = edge;
        setToolTip(edge == EdgeCount ? QString() : label(edge));
        setCursor(edge == EdgeCount ? Qt::ArrowCursor : Qt::PointingHandCursor);
        update();
    }
}

void Preview::leaveEvent(QEvent *) {
    hovering = EdgeCount;
    update();
}

Dialog::Dialog(QWidget *parent, const Summary &summary, QString address, Line initial)
    : QDialog(parent), preview(new Preview(summary)) {
    setObjectName("bordersDialog");
    setWindowTitle("Формат ячеек — Граница");
    auto layout = new QVBoxLayout(this);
    layout->setContentsMargins(18, 15, 18, 15);
    layout->setSpacing(12);
    auto top = new QHBoxLayout;
    auto title = new QLabel("Границы ячеек");
    title->setStyleSheet("font-size:18px;font-weight:bold;color:#125C49;");
    top->addWidget(title, 1);
    auto selection = new QLabel(address);
    selection->setTextFormat(Qt::PlainText);
    selection->setStyleSheet("font-weight:bold;color:#40566B;");
    top->addWidget(selection);
    layout->addLayout(top);
    auto body = new QHBoxLayout;
    body->setSpacing(18);
    layout->addLayout(body, 1);
    auto options = new QVBoxLayout;
    body->addLayout(options);
    options->addWidget(heading("Стиль линии"));
    styles->setObjectName("borderStyles");
    styles->setAccessibleName("Стиль и толщина линии");
    styles->setIconSize(QSize(74, 16));
    styles->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    styles->setStyleSheet("QListWidget{background:white;border:1px solid #D0DBE3;border-radius:4px;}"
                          "QListWidget::item{padding:3px 4px;}"
                          "QListWidget::item:selected{background:#D8EFE6;color:#164F42;}");
    for (int i = 0; i < PatternCount; ++i)
        styles->addItem(label(Pattern(i)));
    styles->setCurrentRow(initial.pattern);
    styles->setMinimumWidth(276);
    styles->setMinimumHeight(14 * (styles->fontMetrics().height() + 6) + 6);
    options->addWidget(styles, 1);
    options->addWidget(heading("Цвет линии"));
    auto swatches = new QHBoxLayout;
    swatches->setSpacing(3);
    const QStringList colors{"000000", "44546A", "FFFFFF", "17679F", "2256B1", "107354", "689B37",
                             "FAB51B", "D46820", "BD3546", "984C90", "6447A1"};
    for (const auto &name : colors) {
        auto chip = new QToolButton;
        const QColor ink("#" + name);
        chip->setObjectName("borderInk" + name);
        chip->setFixedSize(20, 20);
        chip->setToolTip("#" + name);
        chip->setAccessibleName("Цвет #" + name);
        chip->setCheckable(true);
        chip->setStyleSheet(QString("QToolButton{background:#%1;border:1px solid #bfccd6;border-radius:3px;}"
                                    "QToolButton:hover{border:2px solid #486C80;}"
                                    "QToolButton:checked{border:2px solid #107354;}").arg(name));
        connect(chip, &QToolButton::clicked, this, [this, ink] { updateColor(ink); });
        swatches->addWidget(chip);
        palette.append(chip);
    }
    options->addLayout(swatches);
    custom = new QPushButton;
    custom->setObjectName("borderColor");
    custom->setAutoDefault(false);
    custom->setIconSize(QSize(25, 16));
    options->addWidget(custom);
    connect(custom, &QPushButton::clicked, this, [this] {
        auto ink = QColorDialog::getColor(QColor::fromRgb(preview->pen.ink), this, "Цвет линии");
        if (ink.isValid())
            updateColor(ink);
    });
    auto right = new QVBoxLayout;
    body->addLayout(right, 1);
    right->addWidget(heading("Готовые действия"));
    auto presets = new QHBoxLayout;
    right->addLayout(presets);
    for (auto type : {Clear, Outline, Interior, GridLines}) {
        auto button = new QToolButton;
        button->setObjectName("borderPreset" + QString::number(type));
        button->setText(QStringList{"Нет", "Контур", "Внутри", "Все"}.at(type));
        button->setAccessibleName(Borders::title(type));
        button->setToolTip(Borders::title(type));
        button->setIcon(icon(preset(type, {Thin, qRgb(34, 91, 77)}), 34));
        button->setIconSize(QSize(34, 34));
        button->setToolButtonStyle(Qt::ToolButtonTextUnderIcon);
        button->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
        button->setStyleSheet("QToolButton{background:white;border:1px solid #D0DBE3;}"
                              "QToolButton:hover{background:#E4F3EB;border-color:#509979;}");
        button->setEnabled(type != Interior || summary.rows || summary.columns);
        connect(button, &QToolButton::clicked, this, [this, type] { preview->apply(type); });
        presets->addWidget(button);
    }
    right->addSpacing(7);
    right->addWidget(heading("Образец"));
    auto sample = new QGridLayout;
    right->addLayout(sample, 1);
    sample->addWidget(preview, 0, 1, 3, 5);
    auto side = [&](Edge edge, int row, int column) {
        auto button = new QToolButton;
        button->setFixedSize(34, 34);
        button->setIconSize(QSize(22, 22));
        button->setObjectName("border_" + key(edge));
        button->setAccessibleName(label(edge));
        button->setCheckable(true);
        button->setEnabled(summary.enabled(edge));
        sides[edge] = button;
        sample->addWidget(button, row, column, Qt::AlignCenter);
        connect(button, &QToolButton::clicked, this, [this, edge] { preview->toggle(edge); });
    };
    side(Top, 0, 0);
    side(InsideH, 1, 0);
    side(Bottom, 2, 0);
    side(Up, 3, 1);
    side(Left, 3, 2);
    side(InsideV, 3, 3);
    side(Right, 3, 4);
    side(Down, 3, 5);
    for (int i = 1; i < 6; ++i)
        sample->setColumnStretch(i, 1);
    info->setWordWrap(true);
    info->setMinimumHeight(54);
    right->addWidget(info);
    auto buttons = new QDialogButtonBox(QDialogButtonBox::Cancel);
    layout->addWidget(buttons);
    auto reset = buttons->addButton("Вернуть как было", QDialogButtonBox::ResetRole);
    reset->setAutoDefault(false);
    apply = buttons->addButton("Применить", QDialogButtonBox::AcceptRole);
    apply->setObjectName("applyBorders");
    apply->setDefault(true);
    connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    connect(reset, &QPushButton::clicked, this, [this] { preview->reset(); });
    connect(styles, &QListWidget::currentRowChanged, this, [this](int index) {
        if (index >= 0)
            preview->pen.pattern = Pattern(index);
        preview->update();
        refresh();
    });
    preview->changed = [this] { refresh(); };
    preview->pen = initial;
    updateColor(QColor::fromRgb(initial.ink));
    resize(750, sizeHint().height());
}

void Dialog::updateColor(QColor color) {
    preview->pen.ink = color.rgb();
    preview->update();
    for (int i = 0; i < styles->count(); ++i)
        styles->item(i)->setIcon(sample({Pattern(i), color.rgb()}));
    for (auto chip : palette)
        chip->setChecked(chip->objectName() == "borderInk" + color.name().mid(1).toUpper());
    QPixmap chip(25, 16);
    chip.fill(color);
    custom->setIcon(QIcon(chip));
    custom->setText("Другой цвет…   " + color.name().toUpper());
    refresh();
}

void Dialog::refresh() {
    bool mixed = false;
    for (int i = 0; i < EdgeCount; ++i) {
        const auto edge = Edge(i);
        auto side = sides[i];
        const auto current = preview->current(edge);
        const bool varies = preview->mixed(edge);
        mixed |= varies;
        Patch artwork;
        artwork.set(edge, {Thin, varies ? qRgb(133, 152, 165) : qRgb(34, 76, 65)});
        side->setIcon(icon(artwork, 22));
        side->setChecked(bool(current) && !varies);
        side->setToolTip(label(edge) + "  ·  " + (varies ? QString("Разные линии") : label(current.pattern)));
    }
    info->setText(mixed ? "Серые штрихи обозначают разные линии. Изменятся только выбранные стороны."
                         : !preview->pen ? "Нажимайте на линии в образце или на кнопки сторон, чтобы стереть их."
                         : "Выберите стиль и цвет, затем щёлкните по стороне в образце. Повторный щелчок убирает линию.");
    apply->setEnabled(!preview->result().empty());
}
}
