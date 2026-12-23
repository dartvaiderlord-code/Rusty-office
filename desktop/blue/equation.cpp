#include "equation.h"
#include "office.h"

namespace equations {
namespace {
// The Rust converter supplies a normalized Presentation MathML tree. Place
// glyph outlines along a shared mathematical axis at y=0. The same paths
// are used in the dialog and in the document (including non-integer zoom).
struct Box {
    QPainterPath path;
    double width = 0;
    double above = 0;
    double below = 0;
    QString tag;
    QString text;
    QVector<Box> cells;
    void put(const Box &part, double x, double y = 0) {
        path.addPath(part.path.translated(x, y));
        width = qMax(width, x + part.width);
        above = qMax(above, part.above - y);
        below = qMax(below, part.below + y);
    }
    void center(const Box &part, double y) { put(part, (width - part.width) * .5, y); }
    double height() const { return above + below; }
};

QString mathFamily() {
    static const QString family = [] {
        const auto available = QFontDatabase().families();
        for (const QString &name : {QString("Cambria Math"), QString("Latin Modern Math"),
                                    QString("STIX Two Math"), QString("DejaVu Math TeX Gyre")})
            if (available.contains(name))
                return name;
        return QString("Liberation Serif");
    }();
    return family;
}

Box token(QString text, double em, bool italic, bool bold = false) {
    Box b;
    b.text = text;
    if (text.isEmpty())
        return b;
    if (text == "⁡" || text == "⁢" || text == "⁣") {
        b.width = em * .08;
        return b;
    }
    static const QMap<QString, QString> accents{{"̂", "^"}, {"⃗", "→"}, {"̅", "¯"},
                                                {"̃", "~"}, {"̇", "·"}, {"̈", "¨"}};
    text = accents.value(text, text);
    QFont font(mathFamily());
    font.setPixelSize(100);
    font.setItalic(italic);
    font.setBold(bold);
    auto scale = em / 100.;
    QPainterPath glyphs;
    glyphs.addText(0, 0, font, text);
    b.path = QTransform::fromScale(scale, scale).map(glyphs).translated(em * .02, em * .25);
    auto bounds = b.path.boundingRect();
    b.width = qMax(bounds.right(), QFontMetricsF(font).horizontalAdvance(text) * scale) + em * .04;
    b.above = qMax(em * .36, -bounds.top());
    b.below = qMax(em * .27, bounds.bottom());
    return b;
}

// Word may store an entire polynomial in a single m:t. Split the glyphs
// by mathematical role instead of italicising or spacing the entire run.
Box identifier(QString text, double em, const QString &variant) {
    if (variant == "normal" || variant == "bold" || variant == "italic" || variant == "bold-italic") {
        auto result = token(text, em, variant.contains("italic"), variant.contains("bold"));
        if (text.size() == 1 && QString("≤≥≠≈±×÷⋅≡∈∉⊂⊃⊆⊇→←↔⇒⇔∝").contains(text)) {
            result.path.translate(em * .09, 0);
            result.width += em * .18;
        }
        return result;
    }
    if (variant == "double-struck") {
        const QString plain = "CHNPQRZ", special = "ℂℍℕℙℚℝℤ";
        QString letters;
        for (auto ch : text) {
            int i = plain.indexOf(ch);
            if (i >= 0)
                letters += special.at(i);
            else if (ch >= 'A' && ch <= 'Z') {
                const uint cp = 0x1d538u + ch.unicode() - 'A';
                letters += QString::fromUcs4(&cp, 1);
            } else
                letters += ch;
        }
        return token(letters, em, false);
    }
    static const QString binary = "+−-±∓×÷⋅·∪∩⊕⊗∖∧∨";
    static const QString relations = "=<>≠≤≥≡≈≅∼∈∉⊂⊃⊆⊇→←↔⇒⇔∝";
    static const QString upright = "ℂℕℚℝℤℙℍ";
    Box result;
    result.text = text;
    int pos = 0;
    while (pos < text.size()) {
        QChar ch = text.at(pos);
        bool italic = ch.isLetter() && !upright.contains(ch) && !ch.isUpper();
        double pad = relations.contains(ch) ? .15 : binary.contains(ch) ? .09 : 0.;
        int last = pos + 1;
        if (ch.isHighSurrogate() && last < text.size() && text.at(last).isLowSurrogate())
            ++last;
        else if (ch.isDigit())
            while (last < text.size() && text.at(last).isDigit())
                ++last;
        else if (ch.isLetter() && !upright.contains(ch))
            while (last < text.size() && text.at(last).isLetter() &&
                   text.at(last).isUpper() == ch.isUpper() && !upright.contains(text.at(last)))
                ++last;
        auto fragment = text.mid(pos,last-pos);
        if (fragment == "-")
            fragment = "−";
        if (variant == "script" || variant == "fraktur") {
            static const QString capitals = "ABCDEFGHIJKLMNOPQRSTUVWXYZ";
            static const QString script = "𝒜ℬ𝒞𝒟ℰℱ𝒢ℋℐ𝒥𝒦ℒℳ𝒩𝒪𝒫𝒬ℛ𝒮𝒯𝒰𝒱𝒲𝒳𝒴𝒵";
            static const QString gothic = "𝔄𝔅ℭ𝔇𝔈𝔉𝔊ℌℑ𝔍𝔎𝔏𝔐𝔑𝔒𝔓𝔔ℜ𝔖𝔗𝔘𝔙𝔚𝔛𝔜ℨ";
            const auto codepoints = (variant == "script" ? script : gothic).toUcs4();
            QString replacement;
            for (auto letter : fragment) {
                int i = capitals.indexOf(letter);
                replacement += i < 0 ? QString(letter) : QString::fromUcs4(codepoints.constData()+i,1);
            }
            fragment = replacement;
        }
        result.put(token(fragment, em, italic), result.width + pad * em);
        result.width += pad * em;
        pos = last;
    }
    return result;
}

Box sequence(QVector<Box> parts, double em) {
    Box result;
    double above = 0, below = 0;
    for (const auto &part : parts) {
        if (part.tag != "fence") {
            above = qMax(above, part.above);
            below = qMax(below, part.below);
        }
    }
    for (auto &part : parts) {
        auto bounds = part.path.boundingRect();
        if (part.tag == "fence" && above + below > bounds.height() && bounds.height() > 0) {
            double ratio = (above + below + em * .1) / bounds.height();
            double width = qMin(1.45, qSqrt(ratio));
            part.path = QTransform::fromScale(width, ratio).map(part.path);
            part.path.translate(0, (below - above) * .5 - part.path.boundingRect().center().y());
            part.width *= width;
            part.above = above + em * .05;
            part.below = below + em * .05;
        }
        result.put(part, result.width);
    }
    if (parts.isEmpty())
        result.width = em * .1;
    if (parts.size() == 1)
        result.text = parts.first().text;
    return result;
}

Box matrix(const QVector<Box> &rows, double em, bool left) {
    QVector<double> widths;
    double h = 0;
    for (const auto &row : rows) {
        h += row.height() + em * .35;
        for (int i = 0; i < row.cells.size(); ++i) {
            if (i >= widths.size())
                widths.append(0);
            widths[i] = qMax(widths[i], row.cells[i].width);
        }
    }
    Box b;
    double y = (-h + em * .35) * .5;
    for (const auto &row : rows) {
        double x = 0;
        for (int i = 0; i < row.cells.size(); ++i) {
            b.put(row.cells[i], x + (left ? 0 : (widths[i] - row.cells[i].width) * .5), y + row.above);
            x += widths[i] + em * .7;
        }
        y += row.height() + em * .35;
    }
    return b;
}

QPainterPath stroke(const QPainterPath &path, double width) {
    QPainterPathStroker pen;
    pen.setWidth(width);
    pen.setJoinStyle(Qt::RoundJoin);
    pen.setCapStyle(Qt::RoundCap);
    return pen.createStroke(path);
}

Box accent(const Box &body, const Box &mark, double em, bool under) {
    Box result;
    result.put(body, 0);
    const double gap = em * .08, thickness = em * .05;
    const auto symbol = mark.text;
    const double w = qMax(em * .45, body.width);
    double h = em * .20;
    QPainterPath path;
    if (symbol == "̅" || symbol == "¯" || symbol == "‾" || symbol == "_" || symbol == "̲") {
        h = thickness;
        path.addRect(0, 0, w, h);
    } else if (symbol == "⃗" || symbol == "→" || symbol == "←") {
        path.moveTo(0, h * .5);
        path.lineTo(w, h * .5);
        path.moveTo(w - em * .18, 0);
        path.lineTo(w, h * .5);
        path.lineTo(w - em * .18, h);
        path = stroke(path, thickness);
        if (symbol == "←")
            path = QTransform::fromScale(-1, 1).map(path).translated(w,0);
    } else if (symbol == "̂" || symbol == "^" || symbol == "̌") {
        path.moveTo(0, h);
        path.lineTo(w * .5, 0);
        path.lineTo(w, h);
        path = stroke(path, thickness);
        if (symbol == "̌")
            path = QTransform::fromScale(1, -1).map(path).translated(0,h);
    } else if (symbol == "⏟" || symbol == "⏞") {
        const double a = qMin(w * .2, em * .35);
        path.moveTo(0, 0);
        path.cubicTo(a * .3, h * .5, a * .5, h * .5, a, h * .5);
        path.lineTo(w * .5 - a, h * .5);
        path.cubicTo(w * .5 - a * .5, h * .5, w * .5 - a * .2, h * .5, w * .5, h);
        path.cubicTo(w * .5 + a * .2, h * .5, w * .5 + a * .5, h * .5, w * .5 + a, h * .5);
        path.lineTo(w - a, h * .5);
        path.cubicTo(w - a * .5, h * .5, w - a * .3, h * .5, w, 0);
        path = stroke(path, thickness);
        if (symbol == "⏞")
            path = QTransform::fromScale(1,-1).map(path).translated(0,h);
    } else {
        path = mark.path;
        const auto bounds = path.boundingRect();
        path.translate((w - bounds.width()) * .5 - bounds.left(), -bounds.top());
        h = bounds.height();
    }
    if (under) {
        result.path.addPath(path.translated(0,body.below + gap));
        result.below += h + gap;
    } else {
        result.path.addPath(path.translated(0,-body.above - gap - h));
        result.above += h + gap;
    }
    result.width = w;
    return result;
}

Box layout(QXmlStreamReader &xml, double em, int depth, int &budget, QString variant = {}) {
    auto tag = xml.name().toString();
    if (depth > 96 || --budget < 0) {
        xml.raiseError("Слишком сложная формула");
        return {};
    }
    const auto attrs = xml.attributes();
    if (attrs.hasAttribute("mathvariant"))
        variant = attrs.value("mathvariant").toString();
    if (tag == "mspace" || tag == "mprescripts" || tag == "none") {
        Box b;
        b.tag = tag;
        auto width = attrs.value("width").toString();
        if (width.endsWith("em"))
            b.width = em * qBound(0.,width.chopped(2).toDouble(),4.);
        xml.skipCurrentElement();
        return b;
    }
    if (tag == "mi" || tag == "mn" || tag == "mo" || tag == "mtext") {
        bool fence = attrs.value("fence") == "true";
        bool large = attrs.value("largeop") == "true";
        auto text = xml.readElementText();
        if (text.size() > 8192) {
            xml.raiseError("Слишком длинная формула");
            return {};
        }
        auto b = tag == "mi" ? identifier(text, em, variant) :
            token(text, large ? em * 1.4 : em, variant.contains("italic"),variant.contains("bold"));
        if (fence)
            b.tag = "fence";
        return b;
    }
    QVector<Box> args;
    while (xml.readNextStartElement()) {
        double scale = 1;
        if (tag == "mfrac")
            scale = .91;
        if (!args.isEmpty() && (tag == "msup" || tag == "msub" || tag == "msubsup" || tag == "mroot" || tag == "mmultiscripts" ||
                                tag == "munder" || tag == "mover" || tag == "munderover"))
            scale = .71;
        args.append(layout(xml, qMax(8., scale * em), depth + 1, budget, variant));
    }
    Box b;
    double gap = em * .14;
    if (tag == "mtable")
        return matrix(args, em, attrs.value("columnalign") == "left");
    if (tag == "mtr") {
        b = sequence(args, em);
        b.cells = args;
        return b;
    }
    if (tag == "menclose") {
        auto content = sequence(args,em);
        b.put(content,gap);
        b.width += gap;
        b.above += gap;
        b.below += gap;
        QPainterPath border;
        border.addRect(0,-b.above,b.width,b.height());
        b.path.addPath(stroke(border,em*.05));
        return b;
    }
    if (tag == "mphantom") {
        b = sequence(args,em);
        b.path = {};
        return b;
    }
    if (tag == "mmultiscripts" && !args.isEmpty()) {
        int split = 1;
        while (split < args.size() && args[split].tag != "mprescripts")
            ++split;
        const auto &base = args.first();
        auto scripts = [&](int start,int end) {
            for (int i = start; i + 1 < end; i += 2) {
                const double x = b.width;
                b.put(args[i],x,base.below + em * .14);
                b.put(args[i+1],x,-base.above);
            }
        };
        scripts(split + 1,args.size());
        b.put(base,b.width);
        scripts(1,split);
        return b;
    }
    if (tag == "mfrac" && args.size() == 2) {
        if (attrs.value("bevelled") == "true") {
            b.put(args[0],0,-em*.22);
            const double x=b.width+gap;
            b.put(args[1],x+em*.48+gap,em*.22);
            QPainterPath slash;
            slash.moveTo(x,b.below);
            slash.lineTo(x+em*.48,-b.above);
            b.path.addPath(stroke(slash,em*.055));
            return b;
        }
        b.width = qMax(args[0].width, args[1].width) + gap * 2;
        b.center(args[0], -args[0].below - gap);
        b.center(args[1], args[1].above + gap);
        if (attrs.value("linethickness") != "0")
            b.path.addRect(0, -em * .026, b.width, em * .052);
        return b;
    }
    if ((tag == "msqrt" || tag == "mroot") && !args.isEmpty()) {
        auto body = tag == "mroot" ? args.first() : sequence(args, em);
        double x = tag == "mroot" && args.size() == 2 ? qMax(args[1].width - em * .15, 0.) : 0.;
        if (args.size() == 2 && tag == "mroot")
            b.put(args[1], 0, -args[1].below - qMax(em * .19, body.above * .38));
        b.put(body, x + em * .82);
        QPainterPath radical;
        radical.moveTo(x, 0);
        radical.lineTo(x + em * .19, -em * .10);
        radical.lineTo(x + em * .39, body.below);
        radical.lineTo(x + em * .7, -body.above - gap);
        radical.lineTo(b.width + gap, -body.above - gap);
        QPainterPathStroker pen;
        pen.setWidth(em * .065);
        b.path.addPath(pen.createStroke(radical));
        b.width += gap;
        b.above = qMax(b.above, body.above + gap * 1.5);
        return b;
    }
    if (tag == "msub" && args.size() == 2 && args[0].text == "lim")
        tag = "munder";
    if ((tag == "msup" || tag == "msub" || tag == "msubsup") && args.size() >= 2) {
        auto &base = args[0];
        b.put(base, 0);
        if (tag != "msup")
            b.put(args[1], base.width, base.below + em * .12);
        if (tag != "msub")
            b.put(args.last(), base.width, -base.above);
        return b;
    }
    if ((tag == "munder" || tag == "mover" || tag == "munderover") && args.size() >= 2) {
        if (args.size() == 2 && (attrs.value("accent") == "true" || attrs.value("accentunder") == "true"))
            return accent(args[0], args[1], em, tag == "munder");
        for (const auto &a : args)
            b.width = qMax(b.width, a.width);
        b.center(args[0], 0);
        if (tag != "mover")
            b.center(args[1], args[0].below + args[1].above + gap * .6);
        if (tag != "munder")
            b.center(args.last(), -args[0].above - args.last().below - gap * .6);
        return b;
    }
    return sequence(args, em);
}

QPainterPath outline(const QString &mathml, const QString &source) {
    auto fallback = [&] { return token(source.isEmpty() ? QString("[формула]") : source.left(100), 17, false).path; };
    if (mathml.isEmpty() || mathml.size() > 131072)
        return fallback();
    QXmlStreamReader xml(mathml);
    int budget = 8192;
    if (xml.readNextStartElement()) {
        auto box = layout(xml, 19, 0, budget);
        if (!xml.hasError() && !box.path.isEmpty()) {
            box.path.setFillRule(Qt::WindingFill);
            return box.path;
        }
    }
    return fallback();
}
} // namespace

Renderer::Renderer(QTextDocument *document) : QObject(document) {
    document->documentLayout()->registerHandler(ObjectType, this);
}
QPainterPath Renderer::shape(const QTextFormat &format) {
    const auto mathml = format.stringProperty(MathML);
    const auto source = format.stringProperty(Source);
    const auto key = mathml + QChar(0) + source;
    if (auto cached = shapes.object(key))
        return *cached;
    auto path = outline(mathml, source);
    shapes.insert(key, new QPainterPath(path), qMax(1, path.elementCount() + key.size()));
    return path;
}
QSizeF Renderer::intrinsicSize(QTextDocument *document, int, const QTextFormat &format) {
    auto bounds = shape(format).boundingRect().size();
    auto points = format.toCharFormat().fontPointSize();
    auto scale = points > 0 ? qBound(.45, points / 12., 8.) : 1.;
    if (document && document->textWidth() > 0 && bounds.width() > 0) {
        const double line = document->textWidth() - 2 * document->documentMargin() - 8;
        if (line > 20)
            scale = qMin(scale, line / bounds.width());
    }
    return bounds * scale + QSizeF(8, 8);
}
void Renderer::drawObject(QPainter *painter, const QRectF &rect, QTextDocument *, int,
                          const QTextFormat &format) {
    auto path = shape(format);
    const auto bounds = path.boundingRect();
    if (bounds.isEmpty())
        return;
    const auto scale = qMax(.001, qMin((rect.width() - 8.) / bounds.width(),
                                      (rect.height() - 8.) / bounds.height()));
    const auto ink = format.foreground();
    painter->save();
    painter->setRenderHint(QPainter::Antialiasing);
    painter->translate(rect.center());
    painter->scale(scale, scale);
    painter->translate(-bounds.center());
    painter->fillPath(path, ink.style() == Qt::NoBrush ? QBrush(QColor("#172638")) : ink);
    painter->restore();
}
bool isEquation(const QTextFormat &fmt) { return fmt.objectType() == ObjectType && fmt.hasProperty(Source); }
void insert(QTextCursor &cursor, const Obj &expression) {
    auto previous = cursor.charFormat();
    QTextCharFormat fmt;
    if (previous.hasProperty(QTextFormat::FontPointSize))
        fmt.setFontPointSize(previous.fontPointSize());
    if (previous.hasProperty(QTextFormat::ForegroundBrush) && !previous.isAnchor())
        fmt.setForeground(previous.foreground());
    fmt.setObjectType(ObjectType);
    fmt.setProperty(Source, expression["latex"].toString());
    fmt.setProperty(MathML, expression["mathml"].toString());
    fmt.setProperty(Limited, expression["limited"].toBool());
    fmt.setVerticalAlignment(QTextCharFormat::AlignMiddle);
    fmt.setToolTip(expression["limited"].toBool()
                       ? "Исходная формула OfficeMath. При замене её оформление может измениться."
                       : "Дважды щёлкните для изменения уравнения");
    if (isEquation(previous) || previous.isImageFormat()) {
        auto left = cursor;
        left.setPosition(cursor.selectionStart());
        previous = left.charFormat();
        if (isEquation(previous) || previous.isImageFormat())
            previous = left.blockCharFormat();
    }
    cursor.insertText(QString(QChar::ObjectReplacementCharacter), fmt);
    cursor.setCharFormat(previous);
}
QTextCursor nearby(QTextCursor cursor) {
    int pos = cursor.selectionStart();
    for (int start : {pos, pos - 1}) {
        if (start < 0 || cursor.document()->characterAt(start) != QChar::ObjectReplacementCharacter)
            continue;
        auto found = cursor;
        found.setPosition(start);
        found.movePosition(QTextCursor::NextCharacter, QTextCursor::KeepAnchor);
        if (isEquation(found.charFormat()))
            return found;
    }
    return {};
}

Obj edit(QWidget *parent, Worker &worker, const QString &source, bool limited) {
    QDialog dialog(parent);
    dialog.setWindowTitle("Уравнение");
    dialog.setObjectName("equationEditor");
    dialog.resize(740, 460);
    auto layout = new QVBoxLayout(&dialog);
    layout->setContentsMargins(18, 16, 18, 16);
    layout->setSpacing(10);
    if (limited) {
        auto notice = new QLabel("Запись LaTeX может передавать только часть исходной формулы. "
                                 "Проверьте результат перед заменой. При отмене исходная разметка сохранится.");
        notice->setWordWrap(true);
        notice->setStyleSheet("color:#82510e;background:#fff2d6;padding:8px;border-radius:4px;");
        layout->addWidget(notice);
    }
    auto examples = new QComboBox;
    examples->addItem("Выбрать готовое уравнение…");
    examples->addItem("Теорема Пифагора", "a^2+b^2=c^2");
    examples->addItem("Корни квадратного уравнения", R"(x_{1,2}=\frac{-b\pm\sqrt{b^2-4ac}}{2a})");
    examples->addItem("Сумма натуральных чисел", R"(\sum_{i=1}^{n}{i}=\frac{n(n+1)}{2})");
    examples->addItem("Интеграл", R"(\int_{0}^{1}{x^2}dx=\frac{1}{3})");
    examples->addItem("Матрица 2 × 2", R"(A=\begin{pmatrix}a&b\\c&d\end{pmatrix})");
    examples->addItem("Тригонометрическое тождество", R"(\cos^2\theta+\sin^2\theta=1)");
    examples->addItem("Первый замечательный предел", R"(\lim_{x\to0}{\frac{\sin x}{x}}=1)");
    examples->addItem("Число сочетаний", R"(\binom{n}{k}=\frac{n!}{k!(n-k)!})");
    examples->addItem("Модуль числа", R"(|x|=\begin{cases}x&x\ge0\\-x&x<0\end{cases})");
    examples->addItem("Определитель 2 × 2", R"(\begin{vmatrix}a&b\\c&d\end{vmatrix}=ad-bc)");
    layout->addWidget(examples);
    auto bar = new QGridLayout;
    layout->addLayout(bar);
    auto input = new QLineEdit(source);
    input->setObjectName("latex");
    input->setStyleSheet("font:16px 'Liberation Mono';padding:8px;");
    input->setPlaceholderText(R"(Например, \frac{a}{b}+\sqrt{x^2+1})");
    input->setMaxLength(8192);
    input->setClearButtonEnabled(true);
    int n = 0;
    auto add = [&](QString label, QString pattern, QString slot) {
        auto button = new QPushButton(label);
        button->setAutoDefault(false);
        button->setToolTip(pattern);
        bar->addWidget(button, n / 5, n % 5);
        ++n;
        QObject::connect(button, &QPushButton::clicked, &dialog, [input, pattern, slot] {
            auto selected = input->selectedText();
            auto start = input->hasSelectedText() ? input->selectionStart() : input->cursorPosition();
            auto value = pattern;
            int at = pattern.indexOf(slot, pattern.indexOf('{') + 1);
            if (!selected.isEmpty() && !slot.isEmpty())
                value.replace(at, slot.size(), selected);
            input->insert(value);
            input->setFocus();
            if (selected.isEmpty() && !slot.isEmpty())
                input->setSelection(start + at, slot.size());
        });
    };
    add("Дробь", R"(\frac{a}{b})", "a");
    add("Корень", R"(\sqrt{x})", "x");
    add("Степень", "{x}^{2}", "x");
    add("Индекс", "{x}_{i}", "x");
    add("Матрица", R"(\begin{pmatrix}1&2\\3&4\end{pmatrix})", "1");
    add("∑  Сумма", R"(\sum_{i=1}^{n}{x_i})", "x_i");
    add("∫  Интеграл", R"(\int_{a}^{b}{f(x)}dx)", "f(x)");
    add("Вектор", R"(\vec{x})", "x");
    add("Скобки", R"(\left(x\right))", "x");
    add("Предел", R"(\lim_{x\to0}{f(x)})", "f(x)");
    add("Корень n-й", R"(\sqrt[3]{x})", "x");
    add("Сочетания", R"(\binom{n}{k})", "n");
    add("Система", R"(\begin{cases}x+y=9\\x-y=3\end{cases})", "x+y=9");
    add("Произведение", R"(\prod_{i=1}^{n}{a_i})", "a_i");
    add("Надчёркивание", R"(\overline{AB})", "AB");
    auto symbols = new QPushButton("Символы ▾");
    symbols->setAutoDefault(false);
    auto choices = new QMenu(symbols);
    auto group = [&](const QString &title, const QString &characters) {
        auto menu = choices->addMenu(title);
        auto action = new QWidgetAction(menu);
        auto panel = new QWidget;
        auto grid = new QGridLayout(panel);
        grid->setContentsMargins(5, 5, 5, 5);
        grid->setSpacing(2);
        int i = 0;
        for (const auto &symbol : characters.split(' ')) {
            auto key = new QToolButton;
            key->setText(symbol);
            key->setFont(QFont(mathFamily(), 15));
            key->setFixedSize(38, 34);
            key->setAutoRaise(true);
            key->setAccessibleName(symbol);
            grid->addWidget(key, i / 6, i % 6);
            ++i;
            QObject::connect(key, &QToolButton::clicked, &dialog, [=] {
                input->insert(symbol);
                menu->close();
                choices->close();
                input->setFocus();
            });
        }
        action->setDefaultWidget(panel);
        menu->addAction(action);
    };
    group("Греческие буквы", "α β γ δ ε ζ η θ ι κ λ μ ν ξ ο π ρ σ τ υ φ χ ψ ω Γ Δ Θ Λ Ξ Π Σ Υ Φ Ψ Ω");
    group("Операции и сравнения", "± ∓ × ÷ ⋅ ∗ ∘ ⊕ ⊗ ≠ ≈ ≡ ≤ ≥ ≪ ≫ ≅ ∼");
    group("Множества и логика", "ℕ ℤ ℚ ℝ ℂ ∅ ∈ ∉ ⊂ ⊆ ⊃ ⊇ ∩ ∪ ∖ ∀ ∃ ∄ ¬ ∧ ∨ ⇒ ⇔ ∴");
    group("Стрелки и другие знаки", "← → ↔ ↦ ⇐ ⇒ ⇔ ↑ ↓ ∂ ∇ ∞ ∠ ⊥ ∥ ° ℏ ℓ … ⋯ ⋮ ⋱");
    symbols->setMenu(choices);
    bar->addWidget(symbols, 2, 4);
    layout->addWidget(new QLabel("Запись LaTeX · Выделите часть выражения и выберите шаблон"));
    layout->addWidget(input);
    auto preview = new QLabel;
    preview->setStyleSheet("background:white;border:1px solid #d5dfeb;border-radius:6px;color:#51647a;");
    preview->setMinimumHeight(98);
    preview->setAlignment(Qt::AlignCenter);
    preview->setObjectName("equationPreview");
    layout->addWidget(preview, 1);
    auto error = new QLabel;
    error->setWordWrap(true);
    error->setTextFormat(Qt::PlainText);
    error->setStyleSheet("color:#a5363c");
    layout->addWidget(error);
    auto actions = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
    layout->addWidget(actions);
    auto ok = actions->button(QDialogButtonBox::Ok);
    ok->setText(source.isEmpty() ? "Вставить" : "Применить");
    ok->setDefault(true);
    QObject::connect(actions, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    QObject::connect(actions, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    QObject::connect(examples, QOverload<int>::of(&QComboBox::activated), &dialog, [=](int index) {
        if (index > 0) {
            input->setText(examples->itemData(index).toString());
            input->setFocus();
        }
    });
    Obj result;
    QTimer debounce;
    debounce.setSingleShot(true);
    auto refresh = [&] {
        error->clear();
        result = {};
        ok->setEnabled(false);
        if (input->text().trimmed().isEmpty()) {
            preview->setText("Предварительный просмотр");
            return;
        }
        try {
            auto latex = input->text();
            worker.run(
                [&](Engine &e) {
                    result = e.request({{"op", "equation_preview"}, {"latex", latex}}).toObject();
                },
                false);
            auto path = outline(result["mathml"].toString(), latex);
            auto rect = path.boundingRect();
            auto factor = qMin(1.6, qMin(600. / rect.width(), 120. / rect.height()));
            QPixmap image(qCeil(rect.width() * factor) + 8, qCeil(rect.height() * factor) + 8);
            image.fill(Qt::transparent);
            QPainter painter(&image);
            painter.setRenderHint(QPainter::Antialiasing);
            painter.translate(4, 4);
            painter.scale(factor, factor);
            painter.translate(-rect.topLeft());
            painter.fillPath(path, QColor("#17375b"));
            painter.end();
            preview->setPixmap(image);
            ok->setEnabled(!limited || latex != source);
        } catch (const QString &problem) {
            preview->setText("Проверьте команды и скобки");
            error->setText(problem.left(180));
        }
    };
    QObject::connect(&debounce, &QTimer::timeout, &dialog, refresh);
    QObject::connect(input, &QLineEdit::textChanged, &dialog, [&] {
        ok->setEnabled(false);
        debounce.start(120);
    });
    QObject::connect(input, &QLineEdit::returnPressed, &dialog, [&] {
        debounce.stop();
        refresh();
        if (ok->isEnabled())
            dialog.accept();
    });
    refresh();
    input->setFocus();
    return dialog.exec() == QDialog::Accepted ? result : Obj{};
}
} // namespace equations
