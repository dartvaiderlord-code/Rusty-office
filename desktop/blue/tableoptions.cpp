#include "tableproperties.h"
#include "office.h"

#include <numeric>

namespace blueTable {
namespace {
double total(const QVector<double> &widths) {
    return std::accumulate(widths.begin(), widths.end(), 0.);
}

QString measure(double cm) {
    return QLocale(QLocale::Russian).toString(cm, 'f', 2) + " см";
}

QDoubleSpinBox *measurement(QString name, double value, double minimum = 0., double maximum = 55.) {
    auto field = new QDoubleSpinBox;
    field->setObjectName(name);
    field->setLocale(QLocale::Russian);
    field->setDecimals(2);
    field->setSingleStep(.1);
    field->setRange(minimum, maximum);
    field->setSuffix(" см");
    field->setValue(value);
    field->setKeyboardTracking(false);
    field->setMinimumWidth(118);
    return field;
}

void paintLine(QPainter &painter, QPointF a, QPointF b, const Obj &line) {
    auto type = line["style"].toString();
    if (type == "none") {
        painter.setPen(QPen(QColor("#c1cbd6"), 1, Qt::DotLine));
        painter.drawLine(a, b);
        return;
    }
    auto color = QColor("#" + line["color"].toString("94A9C3"));
    auto width = qBound(.75, line["width_pt"].toDouble(.75) / .75, 8.);
    Qt::PenStyle pen = type == "dotted" ? Qt::DotLine : type == "dashed" ? Qt::DashLine : Qt::SolidLine;
    painter.setPen(QPen(color, type == "double" ? qMax(1., width * .45) : width, pen));
    if (type == "double") {
        auto shift = qMax(1., width * .5);
        auto offset = a.x() == b.x() ? QPointF(shift, 0.) : QPointF(0., shift);
        painter.drawLine(a - offset, b - offset);
        painter.drawLine(a + offset, b + offset);
    } else {
        painter.drawLine(a, b);
    }
}

class Sample : public QWidget {
    QTextTable *table;
    const Properties &model;
    QRect selected;
    const QVector<double> &widths;
    const QVector<double> &heights;
    QRect grid;
    QVector<int> x, y;

    QVector<int> offsets(int start, int span, int first, int count,
                         const QVector<double> &lengths) const {
        QVector<int> values{start};
        double sum = 0;
        for (int i = first; i < first + count; ++i)
            sum += lengths.value(i, 1.);
        const auto min = span * .35 / count;
        double pos = start;
        for (int i = first; i < first + count; ++i) {
            pos += min + span * .65 * lengths.value(i, 1.) / qMax(.1, sum);
            values.append(qRound(pos));
        }
        return values;
    }
    QString hit(QPoint point) const {
        if (x.isEmpty() || y.isEmpty() || !QRect(QPoint(x.first(), y.first()), QPoint(x.last(), y.last()))
                                                 .adjusted(-10, -10, 10, 10).contains(point))
            return {};
        int best = 11;
        QString edge;
        for (int i = 0; i < x.size(); ++i) {
            const int d = qAbs(x[i] - point.x());
            if (d < best) {
                best = d;
                edge = i == 0 ? "left" : i == x.size() - 1 ? "right" : "inside_v";
            }
        }
        for (int i = 0; i < y.size(); ++i) {
            const int d = qAbs(y[i] - point.y());
            if (d < best) {
                best = d;
                edge = i == 0 ? "top" : i == y.size() - 1 ? "bottom" : "inside_h";
            }
        }
        return edge;
    }
    void mousePressEvent(QMouseEvent *event) override {
        auto edge = hit(event->pos());
        if (paintEdge && event->button() == Qt::LeftButton && !edge.isEmpty())
            paintEdge(edge);
    }
    void mouseMoveEvent(QMouseEvent *event) override {
        setCursor(paintEdge && !hit(event->pos()).isEmpty() ? Qt::PointingHandCursor : Qt::ArrowCursor);
    }
    void paintEvent(QPaintEvent *) override {
        QPainter p(this);
        p.fillRect(rect(), QColor("#FFFFFF"));
        p.setPen(QColor("#D7E1EC"));
        p.drawRect(rect().adjusted(0, 0, -1, -1));
        const int rows = qMin(5, grid.height()), cols = qMin(4, grid.width());
        if (rows < 1 || cols < 1)
            return;
        const int first = grid.top(), left = grid.left();
        x = offsets(18, width() - 36, left, cols, widths);
        y = offsets(18, height() - 36, first, rows, heights);
        auto style = blueTable::style(table->format());
        auto fallback = borderLine(style["border"].toString("9AACC4"));
        auto font = p.font();
        font.setPixelSize(12);
        p.setFont(font);
        auto position = [&](int row, int column) {
            int r = row == rows - 1 ? grid.bottom() : first + row;
            int c = column == cols - 1 ? grid.right() : left + column;
            return Position(r, c);
        };
        for (int r = 0; r < rows; ++r) {
            for (int c = 0; c < cols; ++c) {
                auto pos = position(r, c);
                auto cell = table->cellAt(pos.first, pos.second);
                auto bounds = QRect(QPoint(x[c], y[r]), QPoint(x[c + 1], y[r + 1]));
                auto custom = model.cells.value(pos);
                auto fill = QColor("#" + custom["fill"].toString());
                if (!fill.isValid()) {
                    auto brush = cell.format().background();
                    fill = brush.style() == Qt::NoBrush ? QColor(Qt::white) : brush.color();
                }
                p.fillRect(bounds, fill);
                if (!paintEdge && selected.contains(pos.second, pos.first))
                    p.fillRect(bounds, QColor(40, 109, 229, 45));
                auto label = cell.firstCursorPosition().block().text();
                if (label.isEmpty())
                    label = QString::number(pos.first + 1) + " · " + QString::number(pos.second + 1);
                p.setPen(fill.lightness() < 115 ? Qt::white : QColor("#234262"));
                if (bounds.height() > 15 && bounds.width() > 20)
                    p.drawText(bounds.adjusted(4, 0, -4, 0), Qt::AlignCenter,
                               p.fontMetrics().elidedText(label, Qt::ElideRight, bounds.width() - 8));
            }
        }
        auto border = [&](QString edge, int r, int c, QPoint a, QPoint b) {
            auto pos = position(r, c);
            paintLine(p, a, b, model.border(edge, pos.first, pos.second,
                                           {table->columns(), table->rows()}, fallback));
        };
        for (int r = 0; r < rows; ++r) {
            for (int c = 0; c < cols; ++c) {
                if (r == 0)
                    border("top", r, c, {x[c], y[r]}, {x[c + 1], y[r]});
                if (c == 0)
                    border("left", r, c, {x[c], y[r]}, {x[c], y[r + 1]});
                border("bottom", r, c, {x[c], y[r + 1]}, {x[c + 1], y[r + 1]});
                border("right", r, c, {x[c + 1], y[r]}, {x[c + 1], y[r + 1]});
            }
        }
    }

public:
    std::function<void(QString)> paintEdge;
    Sample(QTextTable *t, const Properties &data, QRect range, const QVector<double> &w, const QVector<double> &h)
        : table(t), model(data), selected(range), widths(w), heights(h), grid(0, 0, t->columns(), t->rows()) {
        setMinimumSize(310, 196);
        setMouseTracking(true);
        setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    }
    void showRange(QRect range) {
        grid = range;
        update();
    }
};

QPushButton *colorButton(QString title, QString name, QColor initial, std::function<void(QColor)> choose) {
    auto button = new QPushButton(sampleColor(initial), title);
    button->setObjectName(name);
    button->setAutoDefault(false);
    button->setProperty("color", initial);
    auto apply = [button, choose](QColor color) {
        if (!color.isValid())
            return;
        button->setIcon(sampleColor(color));
        button->setProperty("color", color);
        choose(color);
    };
    palette(button, apply, [button, apply, title] {
        apply(QColorDialog::getColor(button->property("color").value<QColor>(), button, title));
    });
    return button;
}

QLabel *help(QString text) {
    auto label = new QLabel(text);
    label->setWordWrap(true);
    label->setMinimumWidth(240);
    label->setMaximumWidth(360);
    return label;
}

QString interval(int start, int count) {
    return count == 1 ? QString::number(start + 1) : QString("%1–%2").arg(start + 1).arg(start + count);
}

QPushButton *command(QString text, QString name, std::function<void()> action) {
    auto button = new QPushButton(text);
    button->setObjectName(name);
    button->setAutoDefault(false);
    QObject::connect(button, &QPushButton::clicked, button, std::move(action));
    return button;
}
} // namespace

bool options(QWidget *parent, QTextCursor cursor, int tab) {
    auto table = cursor.currentTable();
    const auto range = selection(cursor);
    if (!table || range.isEmpty())
        return false;
    const QRect all(0, 0, table->columns(), table->rows());
    auto widths = columnWidths(table), heights = rowHeights(table);
    const auto original = Properties(table->format());
    auto model = original;
    const auto cell = table->cellAt(range.top(), range.left());
    auto local = model.cells.value({range.top(), range.left()});
    auto each = [&](auto fn) {
        for (int r = range.top(); r <= range.bottom(); ++r)
            for (int c = range.left(); c <= range.right(); ++c)
                fn(r, c);
    };
    QDialog dlg(parent);
    dlg.setWindowTitle("Свойства таблицы");
    auto body = new QVBoxLayout(&dlg);
    body->setSpacing(10);
    auto location = new QLabel(QString("%1 %2      •      %3 %4      •      Выбрано ячеек   %5")
                                   .arg(range.height() == 1 ? "Строка" : "Строки")
                                   .arg(interval(range.top(), range.height()))
                                   .arg(range.width() == 1 ? "Столбец" : "Столбцы")
                                   .arg(interval(range.left(), range.width()))
                                   .arg(range.width() * range.height()));
    body->addWidget(location);
    auto tabs = new QTabWidget;
    tabs->setObjectName("tablePropertyPages");
    body->addWidget(tabs);
    auto page = [&](QString title) {
        auto panel = new QWidget;
        auto layout = new QHBoxLayout(panel);
        layout->setSpacing(15);
        tabs->addTab(panel, title);
        return layout;
    };
    auto dimensions = page("Размеры");
    auto cellPage = page("Ячейки");
    auto borders = page("Границы и заливка");
    auto settings = new QVBoxLayout;
    dimensions->addLayout(settings);
    auto tableBox = new QGroupBox("Таблица");
    auto form = new QFormLayout(tableBox);
    settings->addWidget(tableBox);
    auto entire = measurement("preferredWidth", total(widths), .1);
    form->addRow("Общая ширина", entire);
    auto align = new QComboBox;
    align->setObjectName("tableAlignment");
    align->addItems({"Слева", "По центру", "Справа"});
    auto alignment = model.root.value("align").toString();
    align->setCurrentIndex(alignment == "center" ? 1 : alignment == "right" ? 2 : 0);
    form->addRow("Выравнивание", align);
    auto fit = new QCheckBox("Автоподбор по содержимому");
    fit->setObjectName("tableFitText");
    fit->setChecked(model.root.value("autofit").toBool());
    form->addRow(fit);
    auto repeat = new QCheckBox("Повторять первую строку");
    repeat->setObjectName("repeatHeader");
    repeat->setChecked(table->format().headerRowCount() > 0);
    form->addRow(repeat);
    auto sizeBox = new QGroupBox("Выбранные строки и столбцы");
    settings->addWidget(sizeBox);
    auto dimensionsForm = new QFormLayout(sizeBox);
    auto colWidth = measurement("columnWidth", widths.at(range.left()), .1);
    dimensionsForm->addRow("Ширина столбца", colWidth);
    auto rowHeight = measurement("rowHeight", model.root.value("heights_cm").toArray().at(range.top()).toDouble());
    rowHeight->setSpecialValueText("Авто");
    dimensionsForm->addRow("Высота строки", rowHeight);
    auto rule = new QComboBox;
    rule->setObjectName("heightRule");
    rule->addItems({"Автоматически", "Не менее", "Точно"});
    auto currentRule = model.root.value("height_rules").toArray().at(range.top()).toString();
    rule->setCurrentIndex(rowHeight->value() == 0 ? 0 : currentRule == "exact" ? 2 : 1);
    dimensionsForm->addRow("Режим высоты", rule);
    settings->addStretch();
    auto visual = new QVBoxLayout;
    dimensions->addLayout(visual);
    auto sample = new Sample(table, model, range, widths, heights);
    visual->addWidget(sample, 1);
    auto summary = new QLabel;
    summary->setAlignment(Qt::AlignCenter);
    visual->addWidget(summary);

    auto refresh = [&] {
        QSignalBlocker first(entire), second(colWidth), third(fit);
        entire->setValue(total(widths));
        fit->setChecked(model.root.value("autofit").toBool());
        colWidth->setValue(widths.at(range.left()));
        summary->setText(QString("Ширина   %1      •      На странице   %2")
                             .arg(measure(total(widths)), measure(pageWidth(table))));
        sample->update();
    };
    auto scaleWidth = [&](double cm) {
        auto factor = cm / total(widths);
        for (double &width : widths)
            width = qBound(.1, width * factor, 55.);
        columns(model, widths);
        refresh();
    };
    auto dimensionsChanged = [&] {
        int first = range.height() > 1 ? range.top() : 0;
        int last = range.height() > 1 ? range.bottom() : heights.size() - 1;
        double largest = *std::max_element(heights.begin() + first, heights.begin() + last + 1);
        height(model, heights.size(), first, last, largest);
        std::fill(heights.begin() + first, heights.begin() + last + 1, largest);
        QSignalBlocker block(rowHeight), blockRule(rule);
        rowHeight->setValue(largest);
        rule->setCurrentIndex(1);
        refresh();
    };
    auto distribute = [&] {
        int first = range.width() > 1 ? range.left() : 0;
        int last = range.width() > 1 ? range.right() : widths.size() - 1;
        double average = std::accumulate(widths.begin() + first, widths.begin() + last + 1, 0.) / (last - first + 1);
        std::fill(widths.begin() + first, widths.begin() + last + 1, average);
        columns(model, widths);
        refresh();
    };
    auto actions = new QGridLayout;
    visual->addLayout(actions);
    actions->addWidget(command("Уравнять столбцы", "equalWidths", distribute), 0, 0);
    actions->addWidget(command("Уравнять строки", "equalHeights", dimensionsChanged), 0, 1);
    actions->addWidget(command("По ширине страницы", "fitTable", [&] { scaleWidth(pageWidth(table)); }), 1, 0, 1, 2);
    visual->addWidget(help("В Blue высота строки растёт вместе с текстом. В Word режим «Точно» фиксирует высоту."));
    QObject::connect(entire, qOverload<double>(&QDoubleSpinBox::valueChanged), &dlg, scaleWidth);
    QObject::connect(align, qOverload<int>(&QComboBox::currentIndexChanged), &dlg, [&](int value) {
        model.root["align"] = QStringList{"left", "center", "right"}.at(value);
    });
    QObject::connect(fit, &QCheckBox::toggled, &dlg, [&](bool on) {
        if (on)
            model.root["autofit"] = true;
        else
            columns(model, widths);
        refresh();
    });
    QObject::connect(repeat, &QCheckBox::toggled, &dlg, [&](bool on) { model.root["header"] = on; });
    QObject::connect(colWidth, qOverload<double>(&QDoubleSpinBox::valueChanged), &dlg, [&](double cm) {
        for (int i = range.left(); i <= range.right(); ++i)
            widths[i] = cm;
        columns(model, widths);
        refresh();
    });
    auto changeHeight = [&] {
        auto cm = rowHeight->value();
        height(model, heights.size(), range.top(), range.bottom(), cm, rule->currentIndex() == 2 ? "exact" : "at_least");
        for (int r = range.top(); r <= range.bottom(); ++r)
            heights[r] = cm > 0 ? cm : .85;
        refresh();
    };
    QObject::connect(rowHeight, qOverload<double>(&QDoubleSpinBox::valueChanged), &dlg, [&](double cm) {
        QSignalBlocker guard(rule);
        rule->setCurrentIndex(cm == 0 ? 0 : qMax(1, rule->currentIndex()));
        changeHeight();
    });
    QObject::connect(rule, qOverload<int>(&QComboBox::currentIndexChanged), &dlg, [&](int choice) {
        QSignalBlocker guard(rowHeight);
        if (!choice)
            rowHeight->setValue(0);
        else if (rowHeight->value() == 0.)
            rowHeight->setValue(heights.at(range.top()));
        changeHeight();
    });
    refresh();

    auto cellLeft = new QVBoxLayout;
    cellPage->addLayout(cellLeft);
    auto textBox = new QGroupBox("Выделенные ячейки");
    auto textForm = new QFormLayout(textBox);
    cellLeft->addWidget(textBox);
    auto preferred = measurement("preferredCellWidth", local.value("width_cm").toDouble());
    preferred->setSpecialValueText("По столбцу");
    textForm->addRow("Ширина", preferred);
    auto horizontal = new QComboBox;
    horizontal->setObjectName("horizontalAlignment");
    horizontal->addItem(glyph("align-left"), "Слева");
    horizontal->addItem(glyph("align-center"), "По центру");
    horizontal->addItem(glyph("align-right"), "Справа");
    horizontal->addItem(glyph("align-justify"), "По ширине");
    const auto textAlign = cell.firstCursorPosition().blockFormat().alignment();
    horizontal->setCurrentIndex(textAlign & Qt::AlignHCenter ? 1 : textAlign & Qt::AlignRight ? 2 :
                                textAlign & Qt::AlignJustify ? 3 : 0);
    textForm->addRow("По горизонтали", horizontal);
    auto vertical = new QComboBox;
    vertical->setObjectName("verticalAlignment");
    vertical->addItems({"Сверху", "По центру", "Снизу"});
    auto currentVertical = local.value("valign").toString();
    vertical->setCurrentIndex(currentVertical == "center" ? 1 : currentVertical == "bottom" ? 2 : 0);
    textForm->addRow("По вертикали", vertical);
    cellLeft->addWidget(help("В Word можно задать предпочтительную ширину отдельной ячейки. В Blue на экране действует общая сетка столбцов."));
    cellLeft->addStretch();
    auto cellRight = new QVBoxLayout;
    cellPage->addLayout(cellRight);
    auto paddingBox = new QGroupBox("Поля ячеек");
    cellRight->addWidget(paddingBox);
    auto insetForm = new QFormLayout(paddingBox);
    auto insetScope = new QComboBox;
    insetScope->setObjectName("paddingScope");
    insetScope->addItems({"Вся таблица", "Выделенные ячейки"});
    insetForm->addRow("Применить к", insetScope);
    QMap<QString, QDoubleSpinBox *> inputs;
    auto padding = [&](QString key, QString title) {
        auto field = measurement("padding_" + key, 0, 0, 5);
        inputs.insert(key, field);
        insetForm->addRow(title, field);
        QObject::connect(field, qOverload<double>(&QDoubleSpinBox::valueChanged), &dlg, [&, key](double value) {
            auto change = [&](Obj &target) {
                auto fields = target.value("padding_cm").toObject();
                fields[key] = value;
                target["padding_cm"] = fields;
            };
            if (insetScope->currentIndex() == 0) {
                change(model.root);
                for (auto it = model.cells.begin(); it != model.cells.end(); ++it)
                    if (it.value().value("padding_cm").toObject().contains(key))
                        change(it.value());
            } else {
                each([&](int r, int c) { change(model.cells[{r, c}]); });
            }
        });
    };
    padding("top", "Сверху");
    padding("bottom", "Снизу");
    padding("left", "Слева");
    padding("right", "Справа");
    auto loadInsets = [&] {
        auto defaults = model.root.value("padding_cm").toObject();
        auto overrides = model.cells.value({range.top(), range.left()}).value("padding_cm").toObject();
        for (auto it = inputs.begin(); it != inputs.end(); ++it) {
            double value = defaults.value(it.key()).toDouble(7. / pixelsPerCm);
            if (insetScope->currentIndex())
                value = overrides.value(it.key()).toDouble(value);
            QSignalBlocker guard(it.value());
            it.value()->setValue(value);
        }
    };
    QObject::connect(insetScope, qOverload<int>(&QComboBox::currentIndexChanged), &dlg, loadInsets);
    loadInsets();
    cellRight->addWidget(help("Поля задают расстояние от текста до границы ячейки. Измените только нужные стороны."));
    cellRight->addStretch();
    std::optional<Qt::Alignment> paragraphAlignment;
    QObject::connect(horizontal, qOverload<int>(&QComboBox::currentIndexChanged), &dlg, [&](int value) {
        paragraphAlignment = QVector<Qt::Alignment>{Qt::AlignLeft, Qt::AlignHCenter, Qt::AlignRight, Qt::AlignJustify}.at(value);
    });
    QObject::connect(vertical, qOverload<int>(&QComboBox::currentIndexChanged), &dlg, [&](int value) {
        const auto align = QStringList{"top", "center", "bottom"}.at(value);
        each([&](int r, int c) { model.cells[{r, c}]["valign"] = align; });
    });
    QObject::connect(preferred, qOverload<double>(&QDoubleSpinBox::valueChanged), &dlg, [&](double cm) {
        auto next = cm > 0 ? qMax(.1, cm) : 0.;
        preferred->setValue(next);
        each([&](int r, int c) { model.cells[{r, c}]["width_cm"] = next; });
    });

    auto borderLeft = new QVBoxLayout;
    borders->addLayout(borderLeft);
    auto scope = new QComboBox;
    scope->setObjectName("borderScope");
    scope->addItems({"Вся таблица", "Выделенные ячейки"});
    if (range.width() > 1 || range.height() > 1)
        scope->setCurrentIndex(1);
    borderLeft->addWidget(scope);
    auto lineBox = new QGroupBox("Линия");
    auto penForm = new QFormLayout(lineBox);
    borderLeft->addWidget(lineBox);
    auto pen = new QComboBox;
    pen->setObjectName("borderStyle");
    pen->setIconSize({42, 16});
    auto chooseStyle = [&](QString key, QString name) {
        QPixmap line(42, 16);
        line.fill(Qt::transparent);
        QPainter p(&line);
        paintLine(p, {1, 8}, {41, 8}, {{"style", key}, {"color", "3B5A7E"}, {"width_pt", 1.5}});
        p.end();
        pen->addItem(QIcon(line), name, key);
    };
    chooseStyle("single", "Сплошная");
    chooseStyle("double", "Двойная");
    chooseStyle("dashed", "Штриховая");
    chooseStyle("dotted", "Точечная");
    chooseStyle("none", "Нет линии");
    penForm->addRow("Стиль", pen);
    auto thickness = measurement("borderWidth", 1., .25, 6.);
    thickness->setSingleStep(.25);
    thickness->setSuffix(" пт");
    penForm->addRow("Толщина", thickness);
    QColor ink("#2F5597");
    auto penColor = colorButton("Цвет линии", "borderColor", ink, [&](QColor value) { ink = value; });
    penForm->addRow("Цвет", penColor);
    auto diagram = new Sample(table, model, range, widths, heights);
    diagram->setObjectName("borderSample");
    diagram->setToolTip("Нажмите на линию, чтобы применить выбранное оформление.");
    auto active = [&] { return scope->currentIndex() ? range : all; };
    auto paint = [&](QString edge, bool remove) {
        Obj line;
        if (remove || pen->currentData() == "none")
            line["style"] = "none";
        else
            line = {{"style", pen->currentData().toString()}, {"width_pt", thickness->value()},
                    {"color", ink.name().mid(1).toUpper()}};
        model.setBorder(active(), edge, line, !scope->currentIndex());
        diagram->update();
    };
    diagram->paintEdge = [&](QString edge) { paint(edge, false); };
    auto presetBox = new QGroupBox("Наборы границ");
    auto presets = new QGridLayout(presetBox);
    borderLeft->addWidget(presetBox);
    auto preset = [&](QString title, QString name, QStringList lines, bool remove, int row, int column) {
        auto btn = command(title, name, [&, lines, remove] {
            for (const auto &edge : lines)
                paint(edge, remove);
        });
        presets->addWidget(btn, row, column);
    };
    preset("Все", "allBorders", edges, false, 0, 0);
    preset("Нет", "noBorders", edges, true, 0, 1);
    preset("Внешние", "outerBorders", sides, false, 1, 0);
    preset("Внутренние", "innerBorders", {"inside_h", "inside_v"}, false, 1, 1);
    auto currentFill = cell.format().background();
    auto fill = colorButton("Заливка ячеек", "cellFill", currentFill.style() == Qt::NoBrush ? Qt::white : currentFill.color(),
                            [&](QColor value) {
        auto area = active();
        for (int r = area.top(); r <= area.bottom(); ++r)
            for (int c = area.left(); c <= area.right(); ++c)
                model.cells[{r, c}]["fill"] = value.name().mid(1).toUpper();
        diagram->update();
        sample->update();
    });
    borderLeft->addWidget(fill);
    borderLeft->addStretch();
    auto borderRight = new QVBoxLayout;
    borders->addLayout(borderRight, 1);
    borderRight->addWidget(diagram, 1);
    auto controls = new QGridLayout;
    borderRight->addLayout(controls);
    auto side = [&](QString name, QString title, int row, int column) {
        auto btn = command(title, "border_" + name, [&, name] { paint(name, false); });
        controls->addWidget(btn, row, column);
        return btn;
    };
    side("top", "Верхняя", 0, 0);
    side("bottom", "Нижняя", 0, 1);
    side("left", "Левая", 1, 0);
    side("right", "Правая", 1, 1);
    auto insideH = side("inside_h", "Горизонтальные", 2, 0);
    auto insideV = side("inside_v", "Вертикальные", 2, 1);
    auto changeScope = [&] {
        diagram->showRange(active());
        insideH->setEnabled(active().height() > 1);
        insideV->setEnabled(active().width() > 1);
    };
    QObject::connect(scope, qOverload<int>(&QComboBox::currentIndexChanged), &dlg, changeScope);
    changeScope();
    borderRight->addWidget(help("Выберите стиль и щёлкните нужную линию на образце или кнопку границы. Серый пунктир означает отсутствие линии."));
    tabs->setCurrentIndex(tab);
    auto buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
    buttons->button(QDialogButtonBox::Ok)->setDefault(true);
    body->addWidget(buttons);
    QObject::connect(buttons, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
    QObject::connect(buttons, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
    if (dlg.exec() != QDialog::Accepted)
        return false;
    cursor.beginEditBlock();
    if (original.value() != model.value())
        model.update(table);
    if (paragraphAlignment) {
        QTextBlockFormat fmt;
        fmt.setAlignment(*paragraphAlignment);
        each([&](int r, int c) {
            auto target = table->cellAt(r, c);
            auto text = target.firstCursorPosition();
            text.setPosition(target.lastPosition(), QTextCursor::KeepAnchor);
            text.mergeBlockFormat(fmt);
        });
    }
    cursor.endEditBlock();
    return true;
}

void menu(QTextEdit *edit, QMenu *menu, QTextCursor cursor, std::function<void(QTextCursor, int)> open) {
    auto grid = cursor.currentTable();
    auto range = selection(cursor);
    if (!grid || range.isEmpty())
        return;
    if (open) {
        menu->addAction(glyph("settings-2"), "Свойства таблицы…", edit, [=] { open(cursor, 0); });
        menu->addAction(glyph("grid-2x2"), "Границы и заливка…", edit, [=] { open(cursor, 2); });
    }
    auto selectMenu = menu->addMenu(glyph("table-2"), "Выделить");
    auto choose = [&](QString name, QRect area) {
        selectMenu->addAction(name, edit, [=] {
            edit->setTextCursor(select(grid, area));
            edit->setFocus();
        });
    };
    choose("Ячейку", QRect(range.topLeft(), QSize(1, 1)));
    choose("Строки", QRect(0, range.top(), grid->columns(), range.height()));
    choose("Столбцы", QRect(range.left(), 0, range.width(), grid->rows()));
    choose("Таблицу", QRect(0, 0, grid->columns(), grid->rows()));
    auto sizeMenu = menu->addMenu(glyph("ruler"), "Размеры и автоподбор");
    auto size = [&](QString name, SizeAction mode) {
        sizeMenu->addAction(name, edit, [=] {
            if (!edit->isReadOnly()) {
                resize(cursor, mode);
                edit->setTextCursor(cursor);
                edit->setFocus();
            }
        });
    };
    size("По содержимому", SizeAction::FitText);
    size("По ширине страницы", SizeAction::FitPage);
    sizeMenu->addSeparator();
    size("Выровнять ширину столбцов", SizeAction::EqualWidths);
    size("Выровнять высоту строк", SizeAction::EqualHeights);
}
} // namespace blueTable
