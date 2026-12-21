#include "charts.h"
#include <cmath>

namespace SheetCharts {
namespace {
QString number(double n) {
    return std::isfinite(n) ? QLocale(QLocale::Russian).toString(n, 'g', 6) : QString();
}

QColor color(int index) {
    static const QRgb palette[] = {0x4472c4, 0xed7d31, 0x70ad47, 0xffc000, 0x5b9bd5, 0xa5a5a5,
                                  0x264478, 0x9e480e, 0x43682b, 0x997300, 0x255e91, 0x636363};
    return QColor::fromRgb(palette[index % 12]);
}

void text(QPainter &p, QRect rect, const QString &label, int flags = Qt::AlignCenter) {
    p.setPen(QColor("#32445a"));
    p.drawText(rect, flags | Qt::TextSingleLine,
               p.fontMetrics().elidedText(label, Qt::ElideRight, qMax(0, rect.width())));
}

class Canvas : public QWidget {
public:
    Chart chart;
    void paintEvent(QPaintEvent *) override {
        QPainter p(this);
        paint(p, rect(), chart);
    }
};

// Virtual table keeps the source values accessible when labels overlap.
class Data : public QAbstractTableModel {
    Chart chart;
public:
    void load(const Chart &source) {
        beginResetModel();
        chart = source;
        endResetModel();
    }
    int rowCount(const QModelIndex &p = {}) const override { return p.isValid() ? 0 : chart.count(); }
    int columnCount(const QModelIndex &p = {}) const override { return p.isValid() ? 0 : chart.series.size() + 1; }
    QVariant data(const QModelIndex &idx, int role) const override {
        if (!idx.isValid() || role != Qt::DisplayRole)
            return {};
        if (idx.column() == 0)
            return chart.label(idx.row());
        double value = chart.series[idx.column() - 1].values.value(idx.row(), qQNaN());
        return std::isfinite(value) ? QLocale(QLocale::Russian).toString(value, 'g', 15) : QString();
    }
    QVariant headerData(int i, Qt::Orientation o, int role) const override {
        if (role != Qt::DisplayRole)
            return {};
        if (o == Qt::Vertical)
            return i + 1;
        return i == 0 ? QString("Категория") : chart.series.value(i - 1).name;
    }
};
} // namespace

void paint(QPainter &p, QRect bounds, const Chart &chart) {
    p.fillRect(bounds, Qt::white);
    p.setRenderHint(QPainter::Antialiasing);
    auto font = p.font();
    auto titleFont = font;
    titleFont.setPixelSize(19);
    titleFont.setBold(true);
    p.setFont(titleFont);
    text(p, bounds.adjusted(10, 10, -10, 0).intersected(QRect(0, 0, bounds.width(), 45)), chart.title);
    p.setFont(font);
    const int count = chart.count();
    if (!chart.problem.isEmpty() || count == 0 || bounds.width() < 380 || bounds.height() < 210) {
        text(p, bounds, chart.problem.isEmpty() ? QString("Недостаточно места для диаграммы") : chart.problem);
        return;
    }
    const bool pie = chart.type == Chart::Pie, horizontal = chart.type == Chart::Bar;
    auto ink = [&](int i) {
        if (!pie && chart.series[i].color.isValid())
            return chart.series[i].color;
        return color(i);
    };
    const int legendWidth = qMin(200, bounds.width() / 4), legendLeft = bounds.right() - legendWidth;
    const int entries = pie ? count : chart.series.size();
    const int shown = qMin(entries, (bounds.height() - 96) / 26);
    for (int i = 0; i < shown; ++i) {
        int y = 62 + i * 26;
        p.fillRect(legendLeft + 6, y + 6, 12, 12, ink(i));
        text(p, QRect(legendLeft + 25, y, legendWidth - 32, 24),
             pie ? chart.label(i) : chart.series[i].name, Qt::AlignLeft | Qt::AlignVCenter);
    }
    if (shown < entries)
        text(p, QRect(legendLeft, 62 + shown * 26, legendWidth, 24), QString("Ещё %1").arg(entries - shown));

    double scale = 0;
    bool positive = false, negative = false;
    for (const auto &s : chart.series)
        for (auto v : s.values)
            if (std::isfinite(v)) {
                scale = qMax(scale, std::abs(v));
                negative |= v < 0;
                positive |= v > 0;
            }
    if (pie) {
        if (!scale || negative) {
            text(p, QRect(8, 60, legendLeft - 16, bounds.height() - 80),
                 "Нужны неотрицательные значения с ненулевой суммой");
            return;
        }
        auto &values = chart.series.first().values;
        double total = 0;
        for (auto v : values)
            if (std::isfinite(v))
                total += v / scale;
        int d = qMin(legendLeft - 64, bounds.height() - 100);
        QRectF circle((legendLeft - d) / 2., (bounds.height() + 30 - d) / 2., d, d);
        double part = 0;
        for (int i = 0; i < count; ++i) {
            if (!(values[i] > 0))
                continue;
            const double fraction = (values[i] / scale) / total;
            p.setPen(QPen(Qt::white, 1));
            p.setBrush(ink(i));
            p.drawPie(circle, 1440 - qRound(part * 5760),
                      qRound(part * 5760) - qRound((part + fraction) * 5760));
            if (fraction >= .055) {
                double angle = (part + fraction / 2) * 6.283185307179586;
                auto center = circle.center() + QPointF(std::sin(angle), -std::cos(angle)) * (d * .34);
                p.setPen(ink(i).lightness() > 150 ? Qt::black : Qt::white);
                p.drawText(QRectF(center.x() - 25, center.y() - 10, 50, 20), Qt::AlignCenter,
                           QString::number(qRound(fraction * 100)) + "%");
            }
            part += fraction;
        }
        return;
    }

    // Work in normalized coordinates for extremely large or tiny values.
    if (!scale)
        scale = 1;
    auto plot = QRect(horizontal ? 120 : 100, 64, legendLeft - (horizontal ? 155 : 125), bounds.height() - 136);
    const int left = plot.left(), top = plot.top(), w = plot.width(), h = plot.height();
    double lo = negative ? -1 : 0, hi = positive || !negative ? 1 : 0;
    auto axis = [&](double value) { return (value / scale - lo) / (hi - lo); };
    for (int i = 0; i <= 4; ++i) {
        double f = i / 4.;
        auto label = number(scale * (lo + (hi - lo) * f));
        int x = left + qRound(w * f), y = top + h - qRound(h * f);
        p.setPen(QPen(QColor("#dce3ed"), 1));
        if (horizontal) {
            p.drawLine(x, top, x, top + h);
            text(p, QRect(x - 35, top + h + 5, 70, 24), label);
        } else {
            p.drawLine(left, y, left + w, y);
            text(p, QRect(25, y - 11, left - 32, 22), label, Qt::AlignRight | Qt::AlignVCenter);
        }
    }
    text(p, QRect(left, top + h + 33, w, 26), horizontal ? chart.valuesTitle : chart.categoriesTitle);
    p.save();
    p.translate(0, top + h);
    p.rotate(-90);
    text(p, QRect(0, 1, h, 22), horizontal ? chart.categoriesTitle : chart.valuesTitle);
    p.restore();

    const double pitch = (horizontal ? h : w) / double(count);
    const int step = qMax(1, int(std::ceil((horizontal ? 22. : 74.) / pitch)));
    for (int i = 0; i < count; i += step) {
        int offset = qRound((i + .5) * pitch);
        if (horizontal)
            text(p, QRect(26, top + h - offset - 11, left - 32, 22), chart.label(i),
                 Qt::AlignRight | Qt::AlignVCenter);
        else {
            auto width = qMin(120, qRound(step * pitch));
            text(p, QRect(left + offset - width / 2, top + h + 3, width, 25), chart.label(i));
        }
    }
    const double zero = horizontal ? left + w * axis(0) : top + h * (1 - axis(0));
    p.setPen(QPen(QColor("#738396"), 1));
    if (horizontal)
        p.drawLine(QPointF(zero, top), QPointF(zero, top + h));
    else
        p.drawLine(QPointF(left, zero), QPointF(left + w, zero));
    const auto thickness = pitch * .78 / chart.series.size();
    for (int j = 0; j < chart.series.size(); ++j) {
        const auto &s = chart.series[j];
        QPointF previous;
        bool linked = false;
        for (int i = 0; i < s.values.size(); ++i) {
            double v = s.values[i];
            if (!std::isfinite(v)) {
                linked = false;
                continue;
            }
            double pos = (i + .5) * pitch, value = axis(v);
            if (chart.type == Chart::Line) {
                auto point = QPointF(left + pos, top + h * (1 - value));
                p.setPen(QPen(ink(j), 2));
                if (linked)
                    p.drawLine(previous, point);
                if (count < 80 || !linked) {
                    p.setBrush(ink(j));
                    p.drawEllipse(point, 2.5, 2.5);
                }
                linked = true;
                previous = point;
            } else {
                double offset = pos - pitch * .39 + j * thickness;
                QRectF rect = horizontal
                    ? QRectF(zero, top + h - offset - thickness, left + w * value - zero, thickness)
                    : QRectF(left + offset, zero, thickness, top + h * (1 - value) - zero);
                p.fillRect(rect.normalized(), ink(j));
            }
        }
    }
}

void show(QWidget *parent, Worker &worker, const QString &sheet) {
    QVector<Chart> charts;
    worker.run([&](Engine &engine) { charts = read(engine, sheet); });
    if (charts.isEmpty()) {
        QMessageBox::information(parent, "Диаграммы", "На текущем листе нет доступных встроенных диаграмм.");
        return;
    }
    QDialog dialog(parent);
    dialog.setWindowTitle("Диаграммы — " + sheet);
    dialog.resize(850, 560);
    auto layout = new QVBoxLayout(&dialog);
    auto picker = new QComboBox;
    picker->setAccessibleName("Диаграмма");
    picker->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    for (const auto &chart : charts)
        picker->addItem(chart.title);
    layout->addWidget(picker);
    auto tabs = new QTabWidget;
    auto canvas = new Canvas;
    auto table = new QTableView;
    Data data;
    table->setModel(&data);
    table->horizontalHeader()->setDefaultSectionSize(155);
    table->setAlternatingRowColors(true);
    tabs->addTab(canvas, "Диаграмма");
    tabs->addTab(table, "Данные");
    layout->addWidget(tabs, 1);
    auto notice = new QLabel("Часть значений взята из сохранённого кеша диаграммы и может устареть.");
    notice->setWordWrap(true);
    layout->addWidget(notice);
    auto buttons = new QDialogButtonBox(QDialogButtonBox::Close);
    QObject::connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    layout->addWidget(buttons);
    auto select = [&](int i) {
        if (i < 0 || i >= charts.size())
            return;
        canvas->chart = charts[i];
        canvas->update();
        data.load(charts[i]);
        notice->setVisible(charts[i].cached);
    };
    QObject::connect(picker, QOverload<int>::of(&QComboBox::currentIndexChanged), &dialog, select);
    select(0);
    dialog.exec();
}
} // namespace SheetCharts
