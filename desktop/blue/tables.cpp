#include "color_menu.h"
#include "tableproperties.h"

namespace blueTable {
namespace {
constexpr int Style = QTextFormat::UserProperty + 72;
struct Palette {
    const char *name, *header, *stripe, *border;
};
const QVector<Palette> palettes{
    {"Сетка", "DAE6F7", "F0F5FB", "9AACC4"},
    {"Синяя", "BFD8FA", "EAF3FF", "729BCE"},
    {"Бирюзовая", "B7E7DF", "E5F6F2", "65A89F"},
    {"Песочная", "F9DBA2", "FFF5E3", "CEA35E"},
    {"Сиреневая", "DDCEF8", "F4EFFC", "A38CC6"},
    {"Графитовая", "D4DAE0", "EFF2F5", "8693A2"}
};
QColor color(const Obj &style, QString key) {
    return QColor("#" + style[key].toString());
}
}

Obj preset(int index) {
    auto item = palettes.at(index);
    return {{"header", index != 0}, {"banded", index != 0}, {"header_fill", item.header},
            {"row_fill", item.stripe}, {"fill", "FFFFFF"}, {"border", item.border}};
}

Obj style(const QTextTableFormat &format) {
    return format.property(Style).toJsonObject();
}

QColor rowColor(const Obj &style, int row) {
    const bool header = style["header"].toBool();
    if (header && row == 0)
        return color(style, "header_fill");
    const bool stripe = style["banded"].toBool() && (row - int(header)) % 2 == 0;
    return color(style, stripe ? "row_fill" : "fill");
}

QTextTableFormat formatted(QTextTableFormat format, const Obj &style) {
    if (style.isEmpty())
        return format;
    auto border = color(style, "border");
    format.setBorder(border.isValid() ? 1 : 0);
    format.setBorderStyle(border.isValid() ? QTextFrameFormat::BorderStyle_Solid : QTextFrameFormat::BorderStyle_None);
    format.setBorderBrush(border.isValid() ? QBrush(border) : QBrush(Qt::NoBrush));
    format.setHeaderRowCount(style["header"].toBool() ? 1 : 0);
    format.setProperty(Style, style);
    return format;
}

void apply(QTextTable *table, const Obj &style) {
    if (!table || style.isEmpty())
        return;
    auto transaction = table->firstCursorPosition();
    transaction.beginEditBlock();
    auto previous = blueTable::style(table->format());
    auto next = formatted(table->format(), style);
    if (table->format() != next)
        table->setFormat(next);
    for (int r = 0; r < table->rows(); ++r) {
        const auto fill = rowColor(style, r);
        for (int c = 0; c < table->columns(); ++c) {
            auto cell = table->cellAt(r, c);
            if (cell.row() != r || cell.column() != c)
                continue;
            auto fmt = cell.format();
            if (fmt.background() != QBrush(fill)) {
                fmt.setBackground(fill);
                cell.setFormat(fmt);
            }
        }
    }
    if (previous != style) {
        Properties data(table->format());
        data.followStyle(style);
        data.update(table);
    }
    transaction.endEditBlock();
}

Obj patch(int index, const Obj &style) {
    return {{"op", "patch_table_style"}, {"table", index}, {"style", style}};
}

namespace {
QPixmap thumbnail(const Obj &style, QSize size, int rows = 4, int columns = 3) {
    QPixmap result(size);
    result.fill(Qt::transparent);
    QPainter painter(&result);
    auto border = color(style, "border");
    painter.setPen(border.isValid() ? QPen(border) : QPen(Qt::NoPen));
    // Keep a representative slice readable even for very wide tables.
    int n = qBound(1, rows, 5), m = qBound(1, columns, 4);
    int w = (size.width() - 1) / m, h = (size.height() - 1) / n;
    for (int r = 0; r < n; ++r) {
        painter.setBrush(rowColor(style, r));
        for (int c = 0; c < m; ++c) {
            painter.drawRect(c * w, r * h, w, h);
            if (h > 18) {
                painter.save();
                painter.setPen(QColor("#263A52"));
                auto font = painter.font();
                font.setPixelSize(13);
                painter.setFont(font);
                QString value = r == 0 && style["header"].toBool() ? QString("Столбец %1").arg(c + 1)
                                                                  : QString::number(10 * (r + 1) + c);
                painter.drawText(c * w, r * h, w, h, Qt::AlignCenter, value);
                painter.restore();
            }
        }
    }
    return result;
}

} // namespace

QIcon sampleColor(QColor value) { return OfficeColors::sampleColor(value); }

void palette(QPushButton *button, std::function<void(QColor)> choose, std::function<void()> custom) {
    button->setMenu(OfficeColors::palette(button, choose, custom));
}

std::optional<Choice> dialog(QWidget *parent, QTextTable *table) {
    QDialog dlg(parent);
    dlg.setWindowTitle(table ? "Оформление таблицы" : "Вставка таблицы");
    auto body = new QVBoxLayout(&dlg);
    body->setSpacing(12);
    auto dimensions = new QHBoxLayout;
    body->addLayout(dimensions);
    auto rows = new QSpinBox(&dlg), cols = new QSpinBox(&dlg);
    rows->setObjectName("tableRows");
    cols->setObjectName("tableColumns");
    rows->setRange(1, 500);
    cols->setRange(1, 63);
    rows->setValue(4);
    cols->setValue(3);
    if (!table) {
        dimensions->addWidget(new QLabel("Строки"));
        dimensions->addWidget(rows, 1);
        dimensions->addSpacing(12);
        dimensions->addWidget(new QLabel("Столбцы"));
        dimensions->addWidget(cols, 1);
    } else {
        rows->hide();
        cols->hide();
        dimensions->addWidget(new QLabel(QString("Строк   %1      •      Столбцов   %2")
                                             .arg(table->rows()).arg(table->columns())));
    }

    auto options = new QHBoxLayout;
    body->addLayout(options);
    auto settings = new QVBoxLayout;
    auto header = new QCheckBox("Строка заголовка");
    header->setObjectName("tableHeader");
    auto stripes = new QCheckBox("Чередовать строки");
    stripes->setObjectName("tableStripes");
    auto lines = new QCheckBox("Все границы");
    lines->setObjectName("tableBorders");
    settings->addWidget(header);
    settings->addWidget(stripes);
    settings->addWidget(lines);
    settings->addStretch();
    auto preview = new QLabel;
    options->addWidget(preview);
    options->addSpacing(12);
    options->addLayout(settings);
    auto gallery = new QHBoxLayout;
    body->addLayout(gallery);
    auto colors = new QHBoxLayout;
    body->addLayout(colors);

    Obj model = table ? style(table->format()) : Obj{};
    if (model.isEmpty())
        model = preset(0);
    if (!model["header"].toBool())
        model["header_fill"] = preset(1).value("header_fill");
    if (!model["banded"].toBool())
        model["row_fill"] = preset(1).value("row_fill");
    QColor lastBorder = color(model, "border");
    if (!lastBorder.isValid())
        lastBorder = color(preset(0), "border");
    QVector<QToolButton *> tiles;
    QMap<QString, QPushButton *> swatches;
    auto update = [&] {
        QSignalBlocker first(header), second(stripes), third(lines);
        header->setChecked(model["header"].toBool());
        stripes->setChecked(model["banded"].toBool());
        lines->setChecked(model["border"] != "none");
        swatches["header_fill"]->setEnabled(header->isChecked());
        swatches["row_fill"]->setEnabled(stripes->isChecked());
        swatches["border"]->setEnabled(lines->isChecked());
        if (lines->isChecked())
            lastBorder = color(model, "border");
        for (auto it = swatches.begin(); it != swatches.end(); ++it)
            it.value()->setIcon(sampleColor(it.key() == "border" ? lastBorder : color(model, it.key())));
        for (int i = 0; i < tiles.size(); ++i)
            tiles[i]->setChecked(model == preset(i));
        preview->setPixmap(thumbnail(model, {340, 133}, table ? table->rows() : rows->value(),
                                     table ? table->columns() : cols->value()));
    };
    QObject::connect(rows, qOverload<int>(&QSpinBox::valueChanged), &dlg, update);
    QObject::connect(cols, qOverload<int>(&QSpinBox::valueChanged), &dlg, update);
    QObject::connect(header, &QCheckBox::toggled, &dlg, [&](bool on) { model["header"] = on; update(); });
    QObject::connect(stripes, &QCheckBox::toggled, &dlg, [&](bool on) { model["banded"] = on; update(); });
    QObject::connect(lines, &QCheckBox::toggled, &dlg, [&](bool on) {
        model["border"] = on ? lastBorder.name().mid(1).toUpper() : QString("none");
        update();
    });
    for (int i = 0; i < palettes.size(); ++i) {
        auto tile = new QToolButton;
        tile->setObjectName("tablePreset" + QString::number(i));
        tile->setToolButtonStyle(Qt::ToolButtonTextUnderIcon);
        tile->setText(palettes[i].name);
        tile->setIconSize({70, 41});
        tile->setIcon(thumbnail(preset(i), tile->iconSize()));
        tile->setCheckable(true);
        tiles.append(tile);
        gallery->addWidget(tile);
        QObject::connect(tile, &QToolButton::clicked, &dlg, [&, i] { model = preset(i); update(); });
    }
    auto swatch = [&](QString key, QString title) {
        auto button = new QPushButton(title);
        swatches.insert(key, button);
        colors->addWidget(button);
        button->setObjectName("tableColor_" + key);
        button->setAutoDefault(false);
        auto choose = [&, key](QColor value) {
            if (value.isValid()) {
                model[key] = value.name().mid(1).toUpper();
                update();
            }
        };
        palette(button, choose, [&, key, title, choose] {
            choose(QColorDialog::getColor(color(model, key), &dlg, title));
        });
    };
    swatch("header_fill", "Заголовок");
    swatch("row_fill", "Полосы");
    swatch("fill", "Фон");
    swatch("border", "Границы");
    update();
    auto buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
    buttons->button(QDialogButtonBox::Ok)->setDefault(true);
    body->addWidget(buttons);
    QObject::connect(buttons, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
    QObject::connect(buttons, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
    if (dlg.exec() != QDialog::Accepted)
        return {};
    return Choice{rows->value(), cols->value(), model};
}
} // namespace blueTable
