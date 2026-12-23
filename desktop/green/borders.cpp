#include "borders.h"
#include "sheet.h"
#include <algorithm>
#include <cmath>

namespace Borders {
namespace {
struct Name {
    const char *code, *label;
};
constexpr Name edges[] = {
    {"left", "Левая граница"}, {"right", "Правая граница"},
    {"top", "Верхняя граница"}, {"bottom", "Нижняя граница"},
    {"inside_h", "Внутренние горизонтальные"}, {"inside_v", "Внутренние вертикальные"},
    {"diagonal_up", "Диагональ вверх"}, {"diagonal_down", "Диагональ вниз"}};
constexpr Name patterns[] = {
    {"none", "Без линии"}, {"hair", "Волосная"}, {"dotted", "Точечная"}, {"dashed", "Штриховая"},
    {"dashDot", "Штрихпунктирная"}, {"dashDotDot", "С двумя точками"}, {"thin", "Тонкая"},
    {"mediumDashed", "Штриховая средняя"}, {"mediumDashDot", "Штрихпунктирная средняя"},
    {"mediumDashDotDot", "С двумя точками средняя"}, {"slantDashDot", "Косой штрихпунктир"},
    {"medium", "Средняя"}, {"thick", "Толстая"}, {"double", "Двойная"}};
static_assert(std::size(edges) == EdgeCount && std::size(patterns) == PatternCount);

bool flag(const QStringRef &value) { return value == "1" || value == "true"; }

// When both cells define the shared edge, draw it only once. Prefer the
// heavier rule, then the right/bottom rule of the earlier cell.
Line shared(Line a, Line b) { return a.pattern >= b.pattern ? a : b; }

void penStyle(QPen &pen, Pattern pattern, qreal scale) {
    QVector<qreal> dash;
    switch (pattern) {
    case Hair: dash = {1, 1}; break;
    case Dotted: dash = {1, 2}; break;
    case Dashed:
    case MediumDashed: dash = {5, 3}; break;
    case DashDot:
    case MediumDashDot:
    case SlantDashDot: dash = {6, 2, 1, 2}; break;
    case DashDotDot:
    case MediumDashDotDot: dash = {6, 2, 1, 2, 1, 2}; break;
    default: return;
    }
    for (auto &step : dash)
        step = qMax(1., step * scale) / pen.widthF();
    pen.setDashPattern(dash);
}
}

QString key(Edge side) { return edges[side].code; }
QString label(Edge side) { return edges[side].label; }
QString style(Pattern pattern) { return patterns[pattern].code; }
QString label(Pattern pattern) { return patterns[pattern].label; }

Obj Line::json() const {
    Obj value{{"style", style(pattern)}};
    if (*this)
        value["color"] = QColor::fromRgb(ink).name().mid(1).toUpper();
    return value;
}

Cell read(QXmlStreamReader &reader, const WorkbookColors &colors) {
    Cell cell{};
    const auto flags = reader.attributes();
    const bool up = flag(flags.value("diagonalUp")), down = flag(flags.value("diagonalDown"));
    while (reader.readNextStartElement()) {
        const auto side = reader.name().toString();
        const auto code = reader.attributes().value("style").toString();
        Line line;
        for (int i = 1; i < PatternCount; ++i)
            if (code == patterns[i].code)
                line.pattern = Pattern(i);
        while (reader.readNextStartElement()) {
            if (reader.name() == "color") {
                const auto color = colors.resolve(reader.attributes());
                if (color.size() == 6)
                    line.ink = QColor("#" + color).rgb();
            }
            reader.skipCurrentElement();
        }
        if (!line)
            continue;
        if (side == "diagonal") {
            if (up)
                cell[Up] = line;
            if (down)
                cell[Down] = line;
        } else if (side == "start" || side == "left")
            cell[Left] = line;
        else if (side == "end" || side == "right")
            cell[Right] = line;
        else if (side == "horizontal")
            cell[InsideH] = line;
        else if (side == "vertical")
            cell[InsideV] = line;
        else if (side == "top")
            cell[Top] = line;
        else if (side == "bottom")
            cell[Bottom] = line;
    }
    return cell;
}

Summary summarize(const Sheet &sheet, const QVector<QRect> &ranges) {
    Summary result;
    std::array<bool, EdgeCount> visited{};
    auto collect = [&](Edge edge, Line line) {
        if (visited[edge])
            result.mixed[edge] |= result.lines[edge] != line;
        else {
            visited[edge] = true;
            result.lines[edge] = line;
        }
    };
    for (const auto &range : ranges) {
        result.rows |= range.height() > 1;
        result.columns |= range.width() > 1;
        if (sheet.borders.isEmpty())
            continue;
        for (int r = range.top(); r <= range.bottom(); ++r)
            for (int c = range.left(); c <= range.right(); ++c) {
                const auto &cell = sheet.border(r, c);
                collect(c == range.left() ? Left : InsideV, shared(sheet.border(r, c - 1)[Right], cell[Left]));
                collect(r == range.top() ? Top : InsideH, shared(sheet.border(r - 1, c)[Bottom], cell[Top]));
                if (c == range.right())
                    collect(Right, shared(cell[Right], sheet.border(r, c + 1)[Left]));
                if (r == range.bottom())
                    collect(Bottom, shared(cell[Bottom], sheet.border(r + 1, c)[Top]));
                collect(Up, cell[Up]);
                collect(Down, cell[Down]);
            }
    }
    return result;
}

void draw(QPainter &p, QLineF segment, Line line, double zoom) {
    const auto style = line.pattern;
    if (!line || segment.isNull())
        return;
    const bool diagonal = segment.dx() && segment.dy();
    const int weight = style == Thick ? 3 : style >= MediumDashed && style <= Medium ? 2 : 1;
    const auto width = qMax(1, qRound(weight * zoom));
    QPen pen(QColor::fromRgb(line.ink), width, Qt::SolidLine, Qt::FlatCap);
    penStyle(pen, style, zoom);
    p.save();
    p.setRenderHint(QPainter::Antialiasing, diagonal);
    p.setPen(pen);
    if (style == Double) {
        const qreal shift = qMax(1, qRound(zoom));
        const auto direction = segment.normalVector().unitVector();
        const auto offset = (direction.p2() - direction.p1()) * shift;
        p.drawLine(segment.translated(offset));
        p.drawLine(segment.translated(-offset));
    } else if (style == SlantDashDot) {
        p.translate(segment.p1());
        p.rotate(-segment.angle());
        p.shear(-.6, 0);
        p.drawLine(QLineF(0., 0., segment.length(), 0.));
    } else {
        p.drawLine(segment);
    }
    p.restore();
}

// Render only the visible rows and columns. Frozen strips and hidden rows
// can make adjacent screen sections nonconsecutive in the worksheet.
void paint(QPainter &p, const Sheet &sheet, const QVector<Section> &rows, const QVector<Section> &columns,
           double zoom, const QList<QRect> &merged) {
    if ((sheet.borders.isEmpty() && sheet.tables.empty()) || rows.isEmpty() || columns.isEmpty())
        return;
    const int n = columns.size();
    QVector<Cell> visible;
    visible.reserve(n * rows.size());
    for (const auto &row : rows)
        for (const auto &column : columns)
            visible.append(sheet.displayedBorder(row.index, column.index));

    // Some writers store all four edges on the anchor, others distribute
    // them across the perimeter of the merged rectangle.
    for (const auto &area : merged) {
        if (area.left() > columns.last().index || area.right() < columns.first().index ||
            area.top() > rows.last().index || area.bottom() < rows.first().index)
            continue;
        const auto &anchor = sheet.border(area.top(), area.left());
        const auto lower = [](const Section &s, int v) { return s.index < v; };
        int firstCol = std::lower_bound(columns.cbegin(), columns.cend(), area.left(), lower) - columns.cbegin();
        int firstRow = std::lower_bound(rows.cbegin(), rows.cend(), area.top(), lower) - rows.cbegin();
        QRect span;
        for (int y = firstRow; y < rows.size() && rows[y].index <= area.bottom(); ++y)
            for (int x = firstCol; x < n && columns[x].index <= area.right(); ++x) {
                const auto &r = rows[y];
                const auto &c = columns[x];
                auto &cell = visible[y * n + x];
                cell[Left] = c.index == area.left() ? shared(cell[Left], anchor[Left]) : Line{};
                cell[Right] = c.index == area.right() ? shared(cell[Right], anchor[Right]) : Line{};
                cell[Top] = r.index == area.top() ? shared(cell[Top], anchor[Top]) : Line{};
                cell[Bottom] = r.index == area.bottom() ? shared(cell[Bottom], anchor[Bottom]) : Line{};
                cell[Up] = cell[Down] = Line{};
                span |= QRect(QPoint(c.start, r.start), QPoint(c.end, r.end));
            }
        if (span.isValid()) {
            draw(p, QLineF(span.bottomLeft(), span.topRight()), anchor[Up], zoom);
            draw(p, QLineF(span.topLeft(), span.bottomRight()), anchor[Down], zoom);
        }
    }
    for (int y = 0; y < rows.size(); ++y) {
        const int top = rows[y].start, bottom = rows[y].end;
        for (int x = 0; x < n; ++x) {
            const int left = columns[x].start, right = columns[x].end;
            const int index = y * n + x;
            const auto &cell = visible.at(index);
            const auto l = x ? shared(visible.at(index - 1)[Right], cell[Left]) : cell[Left];
            const auto t = y ? shared(visible.at(index - n)[Bottom], cell[Top]) : cell[Top];
            if (l)
                draw(p, QLineF(left, top, left, bottom + 1), l, zoom);
            if (t)
                draw(p, QLineF(left, top, right + 1, top), t, zoom);
            if (x + 1 == n && cell[Right])
                draw(p, QLineF(right, top, right, bottom + 1), cell[Right], zoom);
            if (y + 1 == rows.size() && cell[Bottom])
                draw(p, QLineF(left, bottom, right + 1, bottom), cell[Bottom], zoom);
            if (cell[Up])
                draw(p, QLineF(left, bottom, right, top), cell[Up], zoom);
            if (cell[Down])
                draw(p, QLineF(left, top, right, bottom), cell[Down], zoom);
        }
    }
}
}
