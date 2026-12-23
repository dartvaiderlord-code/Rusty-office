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

// Both axes of a scatter chart are numeric. Use extra precision for the
// span, including opposite signs near the limits of a double.
struct Scale {
    long double lo = 0, hi = 1, step = 1, start = 0;
    bool reversed = false;

    bool configure(double minimum, double maximum, const Axis &options, int ticks) {
        const bool fixedLo = std::isfinite(options.minimum), fixedHi = std::isfinite(options.maximum);
        lo = fixedLo ? options.minimum : minimum;
        hi = fixedHi ? options.maximum : maximum;
        reversed = options.reverse;
        if (hi <= lo) {
            if (fixedHi && fixedLo)
                return false;
            const auto center = fixedHi ? hi : lo;
            const auto delta = center == 0 ? 1.L : std::abs(center * .1L);
            if (!fixedLo)
                lo = center - delta;
            if (!fixedHi)
                hi = center + delta;
        }
        const auto span = hi - lo;
        if (!(span > 0) || !std::isfinite(span))
            return false;
        const auto raw = span / ticks;
        const auto power = std::pow(10.L, std::floor(std::log10(raw)));
        if (!power || !std::isfinite(power))
            return false;
        const auto base = raw / power;
        step = power * (base <= 1 ? 1 : base <= 2 ? 2 : base <= 2.5 ? 2.5 : base <= 5 ? 5 : 10);
        if (std::isfinite(options.major) && options.major > 0 && options.major <= span * 2 &&
            span / options.major <= ticks * 1.5)
            step = options.major;
        if (!fixedLo)
            lo = std::floor((lo - (lo == 0 ? 0 : span * .025L)) / step) * step;
        if (!fixedHi)
            hi = std::ceil((hi + (hi == 0 ? 0 : span * .025L)) / step) * step;
        start = (fixedLo ? lo : std::round(lo / step) * step);
        return hi > lo && std::isfinite(hi - lo);
    }

    double ratio(long double value) const {
        auto fraction = (value - lo) / (hi - lo);
        return double(reversed ? 1 - fraction : fraction);
    }
};

void marker(QPainter &p, const Series &s, QPointF at, QColor ink, bool legend = false) {
    if (s.marker == "none")
        return;
    if (s.markerColor.isValid())
        ink = s.markerColor;
    const auto r = legend ? qMin(7., s.markerSize * .5) : s.markerSize * .5;
    p.setBrush(ink);
    p.setPen(Qt::NoPen);
    const auto x = at.x(), y = at.y();
    if (s.marker == "square")
        p.drawRect(QRectF(x - r, y - r, 2 * r, 2 * r));
    else if (s.marker == "diamond")
        p.drawPolygon(QPolygonF() << QPointF(x, y - r) << QPointF(x + r, y)
                                  << QPointF(x, y + r) << QPointF(x - r, y));
    else if (s.marker == "triangle")
        p.drawPolygon(QPolygonF() << QPointF(x, y - r) << QPointF(x + r, y + r) << QPointF(x - r, y + r));
    else if (s.marker == "plus" || s.marker == "x" || s.marker == "star" || s.marker == "dash") {
        p.setPen(QPen(ink, 1.7));
        if (s.marker != "x") {
            p.drawLine(QPointF(x - r, y), QPointF(x + r, y));
            if (s.marker != "dash")
                p.drawLine(QPointF(x, y - r), QPointF(x, y + r));
        }
        if (s.marker == "x" || s.marker == "star") {
            p.drawLine(QPointF(x - r, y - r), QPointF(x + r, y + r));
            p.drawLine(QPointF(x - r, y + r), QPointF(x + r, y - r));
        }
    } else
        p.drawEllipse(at, r, r);
}

struct ScatterPlot {
    QRectF plot;
    Scale x, y;
    bool valid = false;

    ScatterPlot(const Chart &chart, QRect bounds) {
        const int right = qMin(200, bounds.width() / 4) + 32;
        plot = bounds.adjusted(98, 62, -right, -70);
        if (plot.isEmpty())
            return;
        double xmin = qInf(), xmax = -qInf(), ymin = qInf(), ymax = -qInf();
        for (const auto &s : chart.series)
            for (int i = 0; i < qMin(s.xValues.size(), s.values.size()); ++i) {
                if (!std::isfinite(s.xValues[i]) || !std::isfinite(s.values[i]))
                    continue;
                xmin = qMin(xmin, s.xValues[i]);
                xmax = qMax(xmax, s.xValues[i]);
                ymin = qMin(ymin, s.values[i]);
                ymax = qMax(ymax, s.values[i]);
            }
        valid = std::isfinite(xmin) && x.configure(xmin, xmax, chart.xAxis, qBound(2, int(plot.width() / 76), 10))
                                    && y.configure(ymin, ymax, chart.yAxis, qBound(2, int(plot.height() / 46), 10));
    }

    QPointF point(const Series &s, int i) const {
        return {plot.left() + x.ratio(s.xValues[i]) * plot.width(),
                plot.bottom() - y.ratio(s.values[i]) * plot.height()};
    }

    void ticks(QPainter &p, const Scale &axis, bool across) const {
        for (int i = 0; i <= 24; ++i) {
            auto value = axis.start + i * axis.step;
            if (value > axis.hi + axis.step * 1e-8L)
                break;
            if (std::abs(value) < axis.step * 1e-8L)
                value = 0;
            const double f = axis.ratio(value);
            p.setPen(QPen(QColor(value == 0 ? "#8294aa" : "#dce3ed"), 1));
            const auto label = number(double(value));
            if (across) {
                int pos = qRound(plot.left() + plot.width() * f);
                p.drawLine(QPointF(pos, plot.top()), QPointF(pos, plot.bottom()));
                const double spacing = plot.width() * double(axis.step / (axis.hi - axis.lo));
                const int width = int(qBound(24., spacing, 96.));
                text(p, QRect(pos - width / 2, int(plot.bottom() + 6), width, 23), label);
            } else {
                int pos = qRound(plot.bottom() - plot.height() * f);
                p.drawLine(QPointF(plot.left(), pos), QPointF(plot.right(), pos));
                text(p, QRect(23, pos - 11, int(plot.left()) - 31, 22), label, Qt::AlignRight | Qt::AlignVCenter);
            }
        }
    }

    void draw(QPainter &p, const Chart &chart) const {
        if (!valid) {
            text(p, plot.toRect(), "Проверьте границы числовых осей.");
            return;
        }
        ticks(p, x, true);
        ticks(p, y, false);
        text(p, QRect(int(plot.left()), int(plot.bottom() + 33), int(plot.width()), 26),
             chart.categoriesTitle.isEmpty() ? "X" : chart.categoriesTitle);
        p.save();
        p.translate(0, plot.bottom());
        p.rotate(-90);
        text(p, QRect(0, 1, int(plot.height()), 22), chart.valuesTitle.isEmpty() ? "Y" : chart.valuesTitle);
        p.restore();
        p.save();
        for (int j = 0; j < chart.series.size(); ++j) {
            const auto &s = chart.series[j];
            const QColor ink = s.color.isValid() ? s.color : color(j);
            const int count = qMin(s.xValues.size(), s.values.size());
            if (s.connected) {
                p.save();
                p.setClipRect(plot, Qt::IntersectClip);
                p.setPen(QPen(ink, s.lineWidth, Qt::SolidLine, Qt::RoundCap));
                bool linked = false;
                QPointF prev;
                for (int i = 0; i < count; ++i) {
                    const auto pos = point(s, i);
                    if (!std::isfinite(pos.x()) || !std::isfinite(pos.y())) {
                        linked = false;
                        continue;
                    }
                    if (linked)
                        p.drawLine(prev, pos);
                    prev = pos;
                    linked = true;
                }
                p.restore();
            }
            if (s.marker != "none")
                for (int i = 0; i < count; ++i) {
                    auto pos = point(s, i);
                    if (std::isfinite(pos.x()) && std::isfinite(pos.y()) && plot.contains(pos))
                        marker(p, s, pos, ink);
                }
        }
        p.restore();
    }

    QString tooltip(const Chart &chart, QPoint mouse) const {
        if (!valid)
            return {};
        double nearest = 14;
        QString label;
        for (const auto &s : chart.series)
            for (int i = 0; i < qMin(s.xValues.size(), s.values.size()); ++i) {
                auto pos = point(s, i);
                const auto distance = QLineF(mouse, pos).length();
                if (distance < nearest && plot.contains(pos)) {
                    nearest = distance;
                    const QLocale ru(QLocale::Russian);
                    label = QString("%1\nX = %2\nY = %3").arg(s.name,
                        ru.toString(s.xValues[i], 'g', 15), ru.toString(s.values[i], 'g', 15));
                }
            }
        return label;
    }
};

class Canvas : public QWidget {
public:
    Chart chart;
    bool event(QEvent *event) override {
        if (event->type() == QEvent::ToolTip && chart.type == Chart::Scatter && chart.problem.isEmpty()) {
            auto help = static_cast<QHelpEvent *>(event);
            const auto label = ScatterPlot(chart, rect()).tooltip(chart, help->pos());
            if (!label.isEmpty())
                QToolTip::showText(help->globalPos(), Qt::convertFromPlainText(label), this);
            else
                QToolTip::hideText();
            return true;
        }
        return QWidget::event(event);
    }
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
    int columnCount(const QModelIndex &p = {}) const override {
        return p.isValid() ? 0 : chart.type == Chart::Scatter ? 2 * chart.series.size() : chart.series.size() + 1;
    }
    QVariant data(const QModelIndex &idx, int role) const override {
        if (!idx.isValid() || role != Qt::DisplayRole)
            return {};
        double value;
        if (chart.type == Chart::Scatter) {
            const auto &s = chart.series[idx.column() / 2];
            value = (idx.column() % 2 ? s.values : s.xValues).value(idx.row(), qQNaN());
        } else {
            if (idx.column() == 0)
                return chart.label(idx.row());
            value = chart.series[idx.column() - 1].values.value(idx.row(), qQNaN());
        }
        return std::isfinite(value) ? QLocale(QLocale::Russian).toString(value, 'g', 15) : QString();
    }
    QVariant headerData(int i, Qt::Orientation o, int role) const override {
        if (role != Qt::DisplayRole)
            return {};
        if (o == Qt::Vertical)
            return i + 1;
        if (chart.type == Chart::Scatter)
            return chart.series.value(i / 2).name + (i % 2 ? " · Y" : " · X");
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
        if (chart.type == Chart::Scatter) {
            const auto &s = chart.series[i];
            if (s.connected) {
                p.setPen(QPen(ink(i), qMin(4., s.lineWidth)));
                p.drawLine(legendLeft + 1, y + 12, legendLeft + 23, y + 12);
            }
            marker(p, s, QPointF(legendLeft + 12, y + 12), ink(i), true);
        } else
            p.fillRect(legendLeft + 6, y + 6, 12, 12, ink(i));
        text(p, QRect(legendLeft + 25, y, legendWidth - 32, 24),
             pie ? chart.label(i) : chart.series[i].name, Qt::AlignLeft | Qt::AlignVCenter);
    }
    if (shown < entries)
        text(p, QRect(legendLeft, 62 + shown * 26, legendWidth, 24), QString("Ещё %1").arg(entries - shown));

    if (chart.type == Chart::Scatter) {
        ScatterPlot(chart, bounds).draw(p, chart);
        return;
    }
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
    dialog.setObjectName("chartViewer");
    dialog.resize(850, 560);
    auto layout = new QVBoxLayout(&dialog);
    auto picker = new QComboBox;
    picker->setAccessibleName("Диаграмма");
    picker->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    for (const auto &chart : charts)
        picker->addItem(chart.title);
    layout->addWidget(picker);
    if (charts.size() == 1)
        picker->hide();
    auto tabs = new QTabWidget;
    auto canvas = new Canvas;
    auto table = new QTableView;
    canvas->setObjectName("chartCanvas");
    table->setObjectName("chartValues");
    Data data;
    table->setModel(&data);
    table->horizontalHeader()->setDefaultSectionSize(155);
    table->setAlternatingRowColors(true);
    tabs->addTab(canvas, "Диаграмма");
    tabs->addTab(table, "Данные");
    layout->addWidget(tabs, 1);
    auto notice = new QLabel;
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
        QStringList notes;
        if (charts[i].cached)
            notes << "Часть значений взята из сохранённого кеша диаграммы и может устареть.";
        if (charts[i].straightApproximation)
            notes << "Сглаженные линии показаны прямыми отрезками.";
        if (charts[i].type == Chart::Scatter && charts[i].problem.isEmpty() && notes.isEmpty())
            notes << "Наведите указатель на точку, чтобы увидеть её координаты X и Y.";
        notice->setText(notes.join(" "));
        notice->setVisible(!notes.isEmpty());
    };
    QObject::connect(picker, QOverload<int>::of(&QComboBox::currentIndexChanged), &dialog, select);
    select(0);
    dialog.exec();
}
} // namespace SheetCharts
