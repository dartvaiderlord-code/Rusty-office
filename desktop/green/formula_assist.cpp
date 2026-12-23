#include "formula_assist.h"
#include "sheet.h"
#include <algorithm>

namespace Functions {
namespace {
bool word(QChar c) {
    return c.isLetterOrNumber() || c == '_' || c == '.';
}
bool cyrillic(const QString &s) {
    for (QChar c : s)
        if (c.script() == QChar::Script_Cyrillic)
            return true;
    return false;
}

// Ignore punctuation in quoted values, sheet names, structured references
// and array literals. The callback sees only formula syntax outside them.
template <class Visitor> bool scan(const QString &text, int end, Visitor visit) {
    QChar quote;
    int brackets = 0, braces = 0;
    for (int i = 0; i < end; ++i) {
        const auto ch = text.at(i);
        if (!quote.isNull()) {
            if (ch == quote) {
                if (i + 1 < end && text.at(i + 1) == quote)
                    ++i;
                else
                    quote = QChar();
            }
        } else if (brackets) {
            if (ch == '\'')
                ++i;
            else
                brackets += int(ch == '[') - int(ch == ']');
        } else if (ch == '"' || ch == '\'')
            quote = ch;
        else if (ch == '[')
            ++brackets;
        else if (ch == '{')
            ++braces;
        else if (braces)
            braces -= int(ch == '}');
        else
            visit(i, ch);
    }
    return quote.isNull() && !brackets && !braces;
}

bool decimalComma(const QString &text, int at, bool local) {
    if (!local || at < 1 || at + 1 >= text.size() || !text.at(at + 1).isDigit())
        return false;
    int i = at;
    while (i > 0 && text.at(i - 1).isDigit())
        --i;
    return i < at && (i == 0 || (!word(text.at(i - 1)) && text.at(i - 1) != '$'));
}
}

Point context(const QString &text, int caret) {
    Point result;
    caret = qBound(0, caret, text.size());
    result.start = result.end = caret;
    struct Frame {
        const Spec *spec;
        int argument;
        bool localized;
    };
    QVector<Frame> stack;
    const bool semicolons = text.contains(';');
    result.literal = !scan(text, caret, [&](int i, QChar c) {
        if (c == '(') {
            int from = i;
            while (from > 0 && word(text.at(from - 1)))
                --from;
            auto token = text.mid(from, i - from);
            stack.append(Frame{lookup(token), 0, cyrillic(token)});
        } else if (c == ')' && !stack.isEmpty()) {
            stack.removeLast();
        } else if (!stack.isEmpty() && (c == ';' ||
                   (c == ',' && !decimalComma(text, i, semicolons || stack.last().localized)))) {
            ++stack.last().argument;
        }
    });
    if (result.literal)
        return result;
    for (auto frame = stack.crbegin(); frame != stack.crend(); ++frame) {
        if (!frame->spec)
            continue;
        result.call = frame->spec;
        result.argument = frame->argument;
        result.localized = frame->localized;
        break;
    }
    int start = caret, end = caret;
    while (start && word(text.at(start - 1)))
        --start;
    while (end < text.size() && word(text.at(end)))
        ++end;
    if (start < caret && text.at(start).isLetter() && (start == 0 || !QString("$!").contains(text.at(start - 1))) &&
        (end == text.size() || !QString("![").contains(text.at(end)))) {
        result.token = text.mid(start, caret - start);
        result.start = start;
        result.end = end;
    }
    return result;
}

QStringList arguments(const QString &text, bool *ok) {
    QStringList list;
    int depth = 0, start = 0;
    bool valid = true, local = false;
    scan(text, text.size(), [&](int, QChar ch) { local |= ch == ';'; });
    bool closed = scan(text, text.size(), [&](int i, QChar c) {
        if (c == '(')
            ++depth;
        else if (c == ')') {
            --depth;
            valid &= depth >= 0;
        } else if (!depth && (c == ';' || (c == ',' && !decimalComma(text, i, local)))) {
            list.append(text.mid(start, i - start).trimmed());
            start = i + 1;
        }
    });
    if (!text.isEmpty())
        list.append(text.mid(start).trimmed());
    *ok = valid && closed && depth == 0;
    return list;
}

void anchor(QLineEdit *input) {
    static const QRegularExpression addressPattern(
        R"((?<![\p{L}\d_.$])\$?[A-Za-z]{1,3}\$?[1-9][0-9]{0,6}(?::\$?[A-Za-z]{1,3}\$?[1-9][0-9]{0,6})?(?![\p{L}\d_.$!(]))");
    const auto text = input->text();
    const int caret = input->cursorPosition();
    QBitArray code(text.size());
    scan(text, text.size(), [&](int i, QChar) { code.setBit(i); });
    auto it = addressPattern.globalMatch(text);
    while (it.hasNext()) {
        auto match = it.next();
        if (!code.testBit(match.capturedStart()) || caret < match.capturedStart() || caret > match.capturedEnd())
            continue;
        auto parts = match.captured().split(':');
        for (auto &ref : parts) {
            if (position(ref).x() < 0)
                return;
            const bool column = ref.startsWith('$'), row = ref.lastIndexOf('$') > 0;
            ref.remove('$');
            if (column == row) {
                int i = 0;
                while (i < ref.size() && !ref.at(i).isDigit())
                    ++i;
                ref.insert(i, '$');
            }
            if (!column)
                ref.prepend('$');
        }
        input->setSelection(match.capturedStart(), match.capturedLength());
        input->insert(parts.join(':'));
        return;
    }
}

Assist::Assist(QWidget *owner, QLineEdit *input) : QFrame(owner), edit(input) {
    setObjectName("formulaAssist");
    setFocusPolicy(Qt::NoFocus);
    setStyleSheet("QFrame#formulaAssist {background:palette(base);border:1px solid #679988;"
                  "border-radius:5px;} QTreeWidget {border:0;} QTreeWidget::item {padding:4px;}"
                  "QTreeWidget::item:selected {background:#d7eee3;color:#144837;}");
    auto layout = new QVBoxLayout(this);
    layout->setContentsMargins(6, 5, 6, 5);
    layout->setSpacing(4);
    choices->setObjectName("functionMatches");
    choices->setHeaderHidden(true);
    choices->setRootIsDecorated(false);
    choices->setColumnCount(2);
    choices->setColumnWidth(0, 205);
    choices->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    choices->setFocusPolicy(Qt::NoFocus);
    choices->viewport()->setFocusPolicy(Qt::NoFocus);
    choices->setUniformRowHeights(true);
    choices->setMouseTracking(true);
    tip->setTextFormat(Qt::RichText);
    tip->setWordWrap(true);
    tip->setMargin(3);
    layout->addWidget(choices);
    layout->addWidget(tip);
    connect(choices, &QTreeWidget::itemClicked, this, [this] { complete(); });
    connect(choices, &QTreeWidget::currentItemChanged, this, [this] { updateTip(); });
    connect(edit, &QLineEdit::textChanged, this, [this] { refresh(); });
    connect(edit, &QLineEdit::cursorPositionChanged, this, [this] { refresh(); });
    edit->installEventFilter(this);
    hide();
}

void Assist::refresh(bool force) {
    if (applying)
        return;
    if (!edit->hasFocus() || !edit->text().startsWith('=') || edit->isReadOnly() || edit->hasSelectedText()) {
        hide();
        return;
    }
    point = context(edit->text(), edit->cursorPosition());
    if (point.literal) {
        hide();
        return;
    }
    const auto prefix = normalized(point.token);
    russian = cyrillic(point.token) || (prefix.isEmpty() && point.localized);
    matches.clear();
    const bool inlineName = point.end < edit->text().size() && edit->text().at(point.end) == '(';
    if (force || (!inlineName && !prefix.isEmpty() && point.end == edit->cursorPosition())) {
        for (const auto &spec : catalog()) {
            if (prefix.isEmpty() || normalized(spec.russian).startsWith(prefix) ||
                spec.english.startsWith(prefix) || lookup(prefix) == &spec)
                matches.append(&spec);
        }
        std::sort(matches.begin(), matches.end(), [&](const Spec *a, const Spec *b) {
            const auto &left = russian ? a->russian : a->english;
            const auto &right = russian ? b->russian : b->english;
            if (!prefix.isEmpty() && left.size() != right.size())
                return left.size() < right.size();
            return left < right;
        });
    }
    if (matches.isEmpty() && !point.call) {
        hide();
        return;
    }
    QSignalBlocker guard(choices);
    choices->clear();
    for (auto spec : matches) {
        auto label = russian ? spec->russian : spec->english;
        auto secondary = russian ? spec->english : spec->russian;
        if (secondary != label)
            label += "  ·  " + secondary;
        auto item = new QTreeWidgetItem(choices, {label, spec->description});
        item->setToolTip(0, spec->synopsis(-1, russian));
        item->setToolTip(1, spec->description);
    }
    choices->setVisible(!matches.isEmpty());
    if (!matches.isEmpty()) {
        choices->setCurrentItem(choices->topLevelItem(0));
        choices->setFixedHeight(qMin(6, matches.size()) * qMax(24, choices->sizeHintForRow(0)) + 2);
    }
    setAttribute(Qt::WA_TransparentForMouseEvents, matches.isEmpty());
    updateTip();
    raise();
    show();
}

void Assist::updateTip() {
    const int selection = choices->indexOfTopLevelItem(choices->currentItem());
    auto spec = matches.value(selection, point.call);
    if (!spec)
        return;
    const bool suggesting = !matches.isEmpty();
    const int active = suggesting ? -1 : point.argument;
    const auto label = spec->synopsis(active, suggesting ? russian : point.localized);
    QString help = suggesting ? "↑ ↓ — выбор, Tab — вставить, Esc — скрыть"
                              : spec->parameters.isEmpty() ? spec->description : spec->help(active);
    tip->setText(label + "<br><small>" + help.toHtmlEscaped() + "</small>");
    const int width = qMin(510, parentWidget()->width() - 24);
    const int height = tip->heightForWidth(width - 16) + 18 + (suggesting ? choices->height() + 4 : 0);
    const auto anchor = edit->mapTo(parentWidget(), QPoint(0, edit->height() + 2));
    int left = anchor.x() + edit->inputMethodQuery(Qt::ImCursorRectangle).toRect().left();
    if (!suggesting)
        left = anchor.x() + edit->width() - width;
    setGeometry(qBound(8, left, parentWidget()->width() - width - 8), anchor.y(), width, height);
}

void Assist::complete() {
    auto spec = matches.value(choices->indexOfTopLevelItem(choices->currentItem()));
    if (!spec)
        return;
    QString inserted = russian ? spec->russian : spec->english;
    if (point.end == edit->text().size() || edit->text().at(point.end) != '(')
        inserted += spec->parameters.isEmpty() ? "()" : "(";
    {
        QScopedValueRollback<bool> guard(applying, true);
        edit->setSelection(point.start, point.end - point.start);
        edit->insert(inserted);
    }
    edit->setFocus();
    refresh();
}

bool Assist::eventFilter(QObject *, QEvent *event) {
    if (event->type() == QEvent::FocusOut || event->type() == QEvent::Hide) {
        hide();
        return false;
    }
    if (event->type() != QEvent::KeyPress && event->type() != QEvent::ShortcutOverride)
        return false;
    auto key = static_cast<QKeyEvent *>(event);
    const bool force = key->key() == Qt::Key_Space && key->modifiers() == Qt::ControlModifier &&
                       edit->text().startsWith('=');
    const bool navigation = isVisible() && !matches.isEmpty() && !key->modifiers() &&
                            (key->key() == Qt::Key_Up || key->key() == Qt::Key_Down ||
                             key->key() == Qt::Key_Tab || key->key() == Qt::Key_Escape);
    if (!force && !navigation)
        return false;
    key->accept();
    if (event->type() == QEvent::ShortcutOverride)
        return true;
    if (force)
        refresh(true);
    else if (key->key() == Qt::Key_Escape)
        hide();
    else if (key->key() == Qt::Key_Tab)
        complete();
    else {
        const int row = choices->indexOfTopLevelItem(choices->currentItem());
        const int next = row + (key->key() == Qt::Key_Up ? -1 : 1);
        choices->setCurrentItem(choices->topLevelItem((next + matches.size()) % matches.size()));
    }
    return true;
}
}
