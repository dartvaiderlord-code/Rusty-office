#include "function_dialog.h"
#include "formula_input.h"
#include <algorithm>

namespace Functions {
Dialog::Dialog(QWidget *parent, QString text, int caret, int selected, int length, bool editing)
    : QDialog(parent) {
    setObjectName("functionDialog");
    setWindowTitle("Вставка функции");
    resize(850, 530);
    if (!text.startsWith('=')) {
        text = "=";
        selected = -1;
        caret = 1;
    }
    const auto point = context(text, caret);
    before = text.left(qMax(1, caret));
    after = text.mid(qMax(1, caret));
    const auto open = text.indexOf('(');
    if (selected >= 0) {
        before = text.left(qMax(1, selected));
        after = text.mid(selected + length);
    } else if (open > 1 && text.endsWith(')') && (!editing || caret <= open || caret == text.size())) {
        bool ok = false;
        auto canonical = invariantFormula(text);
        const int start = canonical.indexOf('(') + 1;
        originalArgs = arguments(canonical.mid(start, canonical.size() - start - 1), &ok);
        if (ok && originalArgs.size() <= 255)
            original = lookup(text.mid(1, open - 1));
        if (original) {
            before = "=";
            after.clear();
        }
    }
    if (original) {
        query->setText(original->english);
        drafts.insert(original->english, originalArgs);
    } else if (!editing) {
        before = "=";
        after.clear();
    } else if (selected < 0 && !point.literal) {
        if (!point.token.isEmpty() && point.end == caret &&
            (after.isEmpty() || !after.startsWith('(')) && point.token.back().isLetter()) {
            before = text.left(point.start);
            query->setText(point.token);
        } else if (before.endsWith('(') && point.call && after.isEmpty()) {
            auto start = context(text, caret - 1).start;
            if (start < caret - 1) {
                query->setText(point.call->english);
                before.truncate(start);
            }
        }
    }

    auto root = new QVBoxLayout(this);
    auto top = new QGridLayout;
    top->addWidget(new QLabel("Найти функцию"), 0, 0);
    top->addWidget(new QLabel("Категория"), 0, 1);
    top->setColumnStretch(0, 1);
    query->setObjectName("functionSearch");
    query->setPlaceholderText("Название функции или задача, например «сумма по условию»");
    query->setClearButtonEnabled(true);
    query->setAccessibleName("Поиск по названию или описанию");
    categories->setObjectName("functionCategory");
    categories->setAccessibleName("Категория");
    categories->addItems({"Все категории", "Недавние"});
    for (const auto &spec : catalog())
        if (categories->findText(spec.category) < 0)
            categories->addItem(spec.category);
    top->addWidget(query, 1, 0);
    top->addWidget(categories, 1, 1);
    root->addLayout(top);
    auto body = new QHBoxLayout;
    body->setSpacing(16);
    list->setObjectName("functionList");
    list->setMinimumWidth(245);
    list->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    list->setStyleSheet("QListWidget::item {padding:6px;}");
    auto left = new QVBoxLayout;
    left->addWidget(new QLabel("Выберите функцию"));
    left->addWidget(list, 1);
    body->addLayout(left, 2);
    auto right = new QVBoxLayout;
    signature->setWordWrap(true);
    signature->setStyleSheet("font-weight:600; font-size:15px;");
    description->setWordWrap(true);
    hint->setWordWrap(true);
    hint->setTextFormat(Qt::PlainText);
    hint->setMinimumHeight(44);
    right->addWidget(signature);
    right->addWidget(description);
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setWidgetResizable(true);
    right->addWidget(scroll, 1);
    extra->setAutoDefault(false);
    right->addWidget(extra, 0, Qt::AlignLeft);
    right->addWidget(hint);
    body->addLayout(right, 3);
    root->addLayout(body, 1);
    preview->setObjectName("functionPreview");
    preview->setAccessibleName("Формула для вставки");
    preview->setReadOnly(true);
    root->addWidget(preview);
    auto bottom = new QHBoxLayout;
    auto tip = new QLabel("F4 закрепляет ссылку. Необязательные аргументы указаны в [скобках].");
    tip->setWordWrap(true);
    bottom->addWidget(tip, 1);
    auto buttons = new QDialogButtonBox(QDialogButtonBox::Cancel);
    insert = buttons->addButton("Вставить", QDialogButtonBox::AcceptRole);
    insert->setObjectName("insertFunction");
    insert->setDefault(true);
    bottom->addWidget(buttons);
    root->addLayout(bottom);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    connect(buttons, &QDialogButtonBox::accepted, this, [this] {
        if (!current || !insert->isEnabled())
            return;
        auto recent = QSettings().value("formulas/recent").toStringList();
        recent.removeAll(current->english);
        recent.prepend(current->english);
        QSettings().setValue("formulas/recent", QStringList(recent.mid(0, 12)));
        accept();
    });
    connect(query, &QLineEdit::textChanged, this, [this] { search(); });
    connect(categories, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this] { search(); });
    connect(list, &QListWidget::currentRowChanged, this, [this] { select(); });
    connect(list, &QListWidget::itemDoubleClicked, this, [this] {
        if (!editors.isEmpty())
            editors.first()->setFocus();
        else
            insert->click();
    });
    connect(extra, &QPushButton::clicked, this, [this] {
        int first = editors.size();
        for (int i = 0; i < current->repeat; ++i)
            appendField();
        editors[first]->setFocus();
        validate();
    });
    query->installEventFilter(this);
    search();
    query->setFocus();
    query->selectAll();
}

bool Dialog::eventFilter(QObject *watched, QEvent *event) {
    if (watched == query && event->type() == QEvent::KeyPress) {
        auto key = static_cast<QKeyEvent *>(event)->key();
        if ((key == Qt::Key_Up || key == Qt::Key_Down) && list->count()) {
            list->setCurrentRow(qBound(0, list->currentRow() + (key == Qt::Key_Down ? 1 : -1), list->count() - 1));
            return true;
        }
    } else if (event->type() == QEvent::KeyPress && current) {
        auto key = static_cast<QKeyEvent *>(event);
        if (key->key() == Qt::Key_F4 && key->modifiers() == Qt::NoModifier) {
            if (auto field = qobject_cast<QLineEdit *>(watched)) {
                anchor(field);
                return true;
            }
        }
    } else if (event->type() == QEvent::FocusIn && current) {
        const int index = editors.indexOf(qobject_cast<QLineEdit *>(watched));
        if (index >= 0)
            hint->setText(current->help(index));
    }
    return QDialog::eventFilter(watched, event);
}

QStringList Dialog::values() const {
    QStringList result;
    for (auto edit : editors)
        result << edit->text().trimmed();
    return result;
}

void Dialog::search() {
    const auto term = query->text().trimmed();
    const auto recent = QSettings().value("formulas/recent").toStringList();
    const int filter = categories->currentIndex();
    QVector<const Spec *> results;
    for (const auto &spec : catalog()) {
        if (filter == 1 && !recent.contains(spec.english))
            continue;
        if (filter > 1 && categories->currentText() != spec.category)
            continue;
        if (spec.matches(term))
            results.append(&spec);
    }
    const auto exact = lookup(term);
    const auto prefix = normalized(term);
    auto rank = [&](const Spec *spec) {
        if (spec == exact)
            return -1;
        if (filter == 1)
            return recent.indexOf(spec->english);
        return (normalized(spec->russian).startsWith(prefix) || spec->english.startsWith(prefix)) ? 0 : 1;
    };
    std::sort(results.begin(), results.end(), [&](const Spec *a, const Spec *b) {
        if (rank(a) != rank(b))
            return rank(a) < rank(b);
        return a->russian < b->russian;
    });
    QSignalBlocker guard(list);
    list->clear();
    int row = 0;
    for (auto spec : results) {
        auto name = spec->russian;
        if (name != spec->english)
            name += "   ·   " + spec->english;
        auto item = new QListWidgetItem(name, list);
        item->setData(Qt::UserRole, spec->english);
        item->setToolTip(spec->description);
        if (spec->english == "SUM" && filter == 0 && term.isEmpty())
            row = list->count() - 1;
    }
    list->setCurrentRow(results.isEmpty() ? -1 : row);
    select();
}

void Dialog::appendField(const QString &value) {
    auto field = new QLineEdit(value);
    const int index = editors.size();
    editors.append(field);
    auto label = current->label(index);
    field->setObjectName("functionArg" + QString::number(index + 1));
    field->setAccessibleName(label);
    field->setToolTip(current->help(index));
    field->setPlaceholderText(label.startsWith('[') ? "Можно пропустить" : "Значение, ссылка или выражение");
    field->installEventFilter(this);
    connect(field, &QLineEdit::textChanged, this, [this, index] {
        hint->setText(current->help(index));
        validate();
    });
    fields->addRow(label, field);
    field->show();
    fields->labelForField(field)->show();
    fields->activate();
}

void Dialog::select() {
    auto item = list->currentItem();
    auto spec = item ? lookup(item->data(Qt::UserRole).toString()) : nullptr;
    if (current && spec == current)
        return;
    if (current)
        drafts.insert(current->english, values());
    current = spec;
    editors.clear();
    auto form = new QFrame;
    form->setObjectName("argumentPanel");
    form->setStyleSheet("QFrame#argumentPanel {background:#fff;border:1px solid #d5dde6;border-radius:4px;}");
    fields = new QFormLayout(form);
    fields->setSpacing(10);
    fields->setContentsMargins(12, 12, 12, 10);
    fields->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
    fields->setRowWrapPolicy(QFormLayout::WrapLongRows);
    scroll->setWidget(form);
    if (!current) {
        signature->setText("Нет подходящих функций");
        description->setText("Измените запрос или выберите другую категорию.");
        hint->clear();
        extra->hide();
        preview->clear();
        insert->setEnabled(false);
        return;
    }
    signature->setText(current->synopsis());
    description->setText(current->category + "  ·  " + current->description);
    auto values = drafts.value(current->english);
    for (int i = 0; i < qMax(current->parameters.size(), values.size()); ++i)
        appendField(values.value(i));
    extra->setVisible(current->repeat > 0);
    hint->setText(editors.isEmpty() ? "Функция не требует аргументов." : current->help(0));
    validate();
}

void Dialog::validate() {
    auto args = values();
    while (!args.isEmpty() && args.last().isEmpty())
        args.removeLast();
    templateMode = args.isEmpty() && !editors.isEmpty() && !current->parameters.first().startsWith('[');
    bool valid = true;
    for (int i = 0; i < qMax(args.size(), current->parameters.size()); ++i) {
        if (args.value(i).isEmpty()) {
            if (!templateMode && !current->label(i).startsWith('['))
                valid = false;
            continue;
        }
        auto field = args.at(i);
        if (field.startsWith('='))
            field.remove(0, 1);
        auto expression = invariantFormula("=" + field).mid(1);
        bool closed;
        const auto parts = arguments(expression, &closed);
        if (!closed || parts.size() != 1)
            valid = false;
        args[i] = expression;
    }
    if (current->repeat == 2 && !templateMode && (args.size() - current->parameters.size()) % 2)
        valid = false;
    const auto call = current->english + "(" + args.join(", ") + ")";
    position = before.size() + call.size() - int(templateMode);
    const QString text = before + call + after;
    preview->setText(text);
    preview->setCursorPosition(position);
    insert->setText(templateMode ? "Вставить шаблон" : "Вставить");
    insert->setEnabled(valid && text.size() <= 8192);
    extra->setEnabled(editors.size() + current->repeat <= 255);
    if (!valid)
        hint->setText("Заполните обязательные поля, проверьте скобки и кавычки. В каждом поле один аргумент.");
    if (text.size() > 8192)
        hint->setText("Формула превышает 8192 символа.");
}
}
