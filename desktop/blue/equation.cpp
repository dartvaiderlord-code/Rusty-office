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

Box token(QString text, double em, bool italic) {
    static const QMap<QString, QString> accents{{"̂", "^"}, {"⃗", "→"}, {"̅", "¯"},
                                                {"̃", "~"}, {"̇", "·"}, {"̈", "¨"}};
    text = accents.value(text, text);
    QFont font("Liberation Serif");
    font.setPixelSize(100);
    font.setItalic(italic);
    Box b;
    auto scale = em / 100.;
    QPainterPath glyphs;
    glyphs.addText(0, 0, font, text);
    b.path = QTransform::fromScale(scale, scale).map(glyphs).translated(em * .04, em * .25);
    auto bounds = b.path.boundingRect();
    b.width = qMax(bounds.right(), QFontMetricsF(font).horizontalAdvance(text) * scale) + em * .08;
    b.above = qMax(em * .39, -bounds.top());
    b.below = qMax(em * .29, bounds.bottom());
    return b;
}

Box sequence(QVector<Box> parts, double em) {
    Box result;
    double height = 0;
    for (const auto &part : parts)
        height = qMax(height, part.height());
    for (auto &part : parts) {
        if (part.tag == "fence" && height > part.height() && part.height() > 0) {
            double ratio = height / part.height();
            part.path = QTransform::fromScale(1, ratio).map(part.path);
            part.above *= ratio;
            part.below *= ratio;
        }
        result.put(part, result.width);
    }
    if (parts.isEmpty())
        result.width = em * .1;
    return result;
}

Box matrix(const QVector<Box> &rows, double em) {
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
            b.put(row.cells[i], x + (widths[i] - row.cells[i].width) * .5, y + row.above);
            x += widths[i] + em * .7;
        }
        y += row.height() + em * .35;
    }
    return b;
}

Box layout(QXmlStreamReader &xml, double em, int depth, int &budget) {
    auto tag = xml.name().toString();
    if (depth > 64 || --budget < 0) {
        xml.raiseError("Слишком сложная формула");
        return {};
    }
    if (tag == "mi" || tag == "mn" || tag == "mo" || tag == "mtext") {
        auto attrs = xml.attributes();
        bool fence = attrs.value("fence") == "true";
        bool large = attrs.value("largeop") == "true";
        bool variable = tag == "mi" && attrs.value("mathvariant") != "normal";
        auto text = xml.readElementText();
        auto b = token(text, large ? em * 1.35 : em, variable && text.size() == 1 && text[0].isLetter());
        if (fence)
            b.tag = "fence";
        return b;
    }
    QVector<Box> args;
    while (xml.readNextStartElement()) {
        double scale = 1;
        if (tag == "mfrac")
            scale = .91;
        if (!args.isEmpty() && (tag == "msup" || tag == "msub" || tag == "msubsup" || tag == "mroot" ||
                                tag == "munder" || tag == "mover" || tag == "munderover"))
            scale = .71;
        args.append(layout(xml, qMax(8., scale * em), depth + 1, budget));
    }
    Box b;
    double gap = em * .14;
    if (tag == "mtable")
        return matrix(args, em);
    if (tag == "mtr") {
        b = sequence(args, em);
        b.cells = args;
        return b;
    }
    if (tag == "mfrac" && args.size() == 2) {
        b.width = qMax(args[0].width, args[1].width) + gap * 2;
        b.center(args[0], -args[0].below - gap);
        b.center(args[1], args[1].above + gap);
        b.path.addRect(0, -em * .026, b.width, em * .052);
        return b;
    }
    if ((tag == "msqrt" || tag == "mroot") && !args.isEmpty()) {
        auto body = tag == "mroot" ? args.first() : sequence(args, em);
        double x = tag == "mroot" && args.size() == 2 ? qMax(args[1].width - em * .22, 0.) : 0.;
        if (args.size() == 2 && tag == "mroot")
            b.put(args[1], 0, -args[1].below - em * .04);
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

QPainterPath outline(const QString &mathml) {
    if (mathml.isEmpty() || mathml.size() > 65536)
        return token("ƒ(x)", 19, false).path;
    QXmlStreamReader xml(mathml);
    int budget = 2048;
    if (xml.readNextStartElement()) {
        auto box = layout(xml, 19, 0, budget);
        if (!xml.hasError() && !box.path.isEmpty()) {
            box.path.setFillRule(Qt::WindingFill);
            return box.path;
        }
    }
    return token("ƒ(x)", 19, false).path;
}
} // namespace

Renderer::Renderer(QTextDocument *document) : QObject(document) {
    document->documentLayout()->registerHandler(ObjectType, this);
}
QPainterPath Renderer::shape(const QTextFormat &format) {
    const auto key = format.stringProperty(MathML);
    if (auto cached = shapes.object(key))
        return *cached;
    auto path = outline(key);
    shapes.insert(key, new QPainterPath(path), qMax(1, path.elementCount() + key.size()));
    return path;
}
QSizeF Renderer::intrinsicSize(QTextDocument *, int, const QTextFormat &format) {
    return shape(format).boundingRect().size() + QSizeF(10, 10);
}
void Renderer::drawObject(QPainter *painter, const QRectF &rect, QTextDocument *, int,
                          const QTextFormat &format) {
    auto path = shape(format);
    painter->save();
    painter->setRenderHint(QPainter::Antialiasing);
    painter->translate(rect.center() - path.boundingRect().center());
    painter->fillPath(path, QColor("#172638"));
    painter->restore();
}
bool isEquation(const QTextFormat &fmt) { return fmt.objectType() == ObjectType && fmt.hasProperty(Source); }
void insert(QTextCursor &cursor, const Obj &expression) {
    QTextCharFormat fmt;
    fmt.setObjectType(ObjectType);
    fmt.setProperty(Source, expression["latex"].toString());
    fmt.setProperty(MathML, expression["mathml"].toString());
    fmt.setVerticalAlignment(QTextCharFormat::AlignMiddle);
    fmt.setToolTip("Дважды щёлкните для изменения уравнения");
    auto previous = cursor.charFormat();
    cursor.insertText(QString(QChar::ObjectReplacementCharacter), fmt);
    cursor.setCharFormat(isEquation(previous) ? QTextCharFormat() : previous);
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

Obj edit(QWidget *parent, Worker &worker, const QString &source) {
    QDialog dialog(parent);
    dialog.setWindowTitle("Уравнение");
    dialog.setObjectName("equationEditor");
    dialog.resize(680, 370);
    auto layout = new QVBoxLayout(&dialog);
    layout->setContentsMargins(18, 16, 18, 16);
    layout->setSpacing(10);
    auto examples = new QComboBox;
    examples->addItem("Выбрать готовое уравнение…");
    examples->addItem("Теорема Пифагора", "a^2+b^2=c^2");
    examples->addItem("Корни квадратного уравнения", R"(x_{1,2}=\frac{-b\pm\sqrt{b^2-4ac}}{2a})");
    examples->addItem("Сумма натуральных чисел", R"(\sum_{i=1}^{n}{i}=\frac{n(n+1)}{2})");
    examples->addItem("Интеграл", R"(\int_{0}^{1}{x^2}dx=\frac{1}{3})");
    examples->addItem("Матрица 2 × 2", R"(A=\begin{pmatrix}a&b\\c&d\end{pmatrix})");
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
    auto symbols = new QPushButton("Символы ▾");
    auto choices = new QMenu(symbols);
    for (QString symbol : QString("α β γ δ ε θ λ μ π ρ σ φ ω Δ Σ Ω ∞ ± × ÷ · ≠ ≈ ≤ ≥ ∈ →").split(' '))
        choices->addAction(symbol, &dialog, [input, symbol] {
            input->insert(symbol);
            input->setFocus();
        });
    symbols->setMenu(choices);
    bar->addWidget(symbols, 1, 4);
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
            auto path = outline(result["mathml"].toString());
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
            ok->setEnabled(true);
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
