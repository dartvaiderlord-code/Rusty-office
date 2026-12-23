#pragma once
#include "office.h"

// Keep the original fragment address even when the visible list is filtered.
// A single Word submission writes every edited fragment, including hidden rows.
class StoryDialog : public QDialog {
    QTreeWidget *list = new QTreeWidget;
    QLineEdit *search = new QLineEdit;
    QLineEdit *editor = new QLineEdit;
    QPushButton *reset = new QPushButton("Вернуть исходный текст");
    QPushButton *save = new QPushButton(glyph("save"), "Сохранить копию…");
    QLabel *summary = new QLabel;
    QMap<int, QString> changed;
    QVector<Obj> originals;

    int current() const {
        return list->indexOfTopLevelItem(list->currentItem());
    }
    void select() {
        const int i = current();
        const QSignalBlocker guard(editor);
        editor->setEnabled(i >= 0);
        editor->setText(i < 0 ? QString() : changed.value(i, originals.at(i)["from"].toString()));
        reset->setEnabled(changed.contains(i));
    }
    void updateSummary() {
        save->setEnabled(!changed.isEmpty());
        summary->setText(QString("Фрагментов в документе — %1. Изменено — %2.")
                             .arg(originals.size()).arg(changed.size()));
    }
    void filter() {
        const QSignalBlocker guard(list);
        auto term = search->text().trimmed();
        QTreeWidgetItem *first = nullptr;
        for (int i = 0; i < list->topLevelItemCount(); ++i) {
            auto item = list->topLevelItem(i);
            bool match = item->text(0).contains(term, Qt::CaseInsensitive)
                         || originals.at(i)["from"].toString().contains(term, Qt::CaseInsensitive)
                         || changed.value(i).contains(term, Qt::CaseInsensitive);
            item->setHidden(!match);
            if (match && !first)
                first = item;
        }
        if (!list->currentItem() || list->currentItem()->isHidden())
            list->setCurrentItem(first);
        select();
    }
    void edit(const QString &text) {
        const int i = current();
        if (i < 0 || editor->isReadOnly())
            return;
        if (text == originals.at(i)["from"].toString())
            changed.remove(i);
        else
            changed.insert(i, text);
        list->currentItem()->setText(2, changed.contains(i) ? text.isEmpty() ? "Удалено" : text.left(200)
                                                           : QString());
        reset->setEnabled(changed.contains(i));
        updateSummary();
    }
    void add(const Obj &story) {
        const auto kind = story["kind"].toString();
        QString label = kind == "header" ? "Верхний колонтитул" : kind == "footer" ? "Нижний колонтитул"
                        : kind == "footnotes" ? "Сноска" : "Концевая сноска";
        const auto sections = story["sections"].toArray();
        if (!sections.isEmpty()) {
            auto section = sections.first().toObject();
            auto type = section["variant"].toString();
            label += QString(" · %1").arg(section["section"].toInt() + 1);
            if (type == "first")
                label += " · первая";
            else if (type == "even")
                label += " · чётные";
            if (sections.size() > 1)
                label += QString(" (+%1)").arg(sections.size() - 1);
        }
        for (const auto &entry : story["fragments"].toArray()) {
            auto f = entry.toObject();
            auto title = label;
            if (f["note_id"].isDouble())
                title += QString(" · ID %1").arg(f["note_id"].toInt());
            auto text = f["text"].toString();
            auto item = new QTreeWidgetItem(list, {title, text.left(200), QString()});
            item->setToolTip(0, QString("%1 · абзац %2").arg(story["part"].toString())
                                                       .arg(f["paragraph"].toInt() + 1));
            originals.append(Obj{{"op", "patch_story"}, {"part", story["part"]},
                                 {"index", f["index"]}, {"from", text}});
        }
    }
    void reject() override {
        if (changed.isEmpty() ||
            QMessageBox::question(this, windowTitle(), "Закрыть без сохранения изменений в копии?",
                                  QMessageBox::Discard | QMessageBox::Cancel, QMessageBox::Cancel)
                == QMessageBox::Discard)
            QDialog::reject();
    }

public:
    Array edits() const {
        Array result;
        for (auto it = changed.cbegin(); it != changed.cend(); ++it) {
            auto patch = originals.at(it.key());
            patch["text"] = it.value();
            result.append(patch);
        }
        return result;
    }

    StoryDialog(QWidget *parent, const Array &stories, bool editable, Action saveCopy) : QDialog(parent) {
        setWindowTitle("Сноски и колонтитулы");
        resize(820, 470);
        auto layout = new QVBoxLayout(this);
        auto info = new QLabel(editable ? "Выберите фрагмент и исправьте текст внизу. "
            "Общий колонтитул изменится во всех связанных разделах копии. "
            "Поля и номера страниц сохранятся." : "Документ доступен только для чтения.");
        info->setWordWrap(true);
        layout->addWidget(info);
        search->setObjectName("storySearch");
        search->setPlaceholderText("Поиск по тексту и типу фрагмента");
        search->setClearButtonEnabled(true);
        layout->addWidget(search);
        list->setObjectName("storyList");
        list->setHeaderLabels({"Фрагмент и раздел", "Исходный текст", "Новый текст"});
        list->setRootIsDecorated(false);
        list->setAlternatingRowColors(true);
        list->setUniformRowHeights(true);
        list->setColumnWidth(0, 248);
        list->header()->setSectionResizeMode(1, QHeaderView::Stretch);
        list->header()->setSectionResizeMode(2, QHeaderView::Stretch);
        layout->addWidget(list, 1);
        for (const auto &part : stories)
            add(part.toObject());
        editor->setObjectName("storyText");
        editor->setMaxLength(4 << 20);
        editor->setReadOnly(!editable);
        editor->setPlaceholderText("Текст фрагмента");
        auto line = row();
        line->addWidget(editor, 1);
        line->addWidget(reset);
        layout->addLayout(line);
        auto buttons = row();
        auto close = new QPushButton("Закрыть");
        buttons->addWidget(summary, 1);
        buttons->addWidget(save);
        buttons->addWidget(close);
        layout->addLayout(buttons);
        for (auto button : {reset, save, close})
            button->setAutoDefault(false);
        connect(reset, &QPushButton::clicked, this, [this] {
            if (current() >= 0)
                editor->setText(originals.at(current())["from"].toString());
        });
        connect(close, &QPushButton::clicked, this, [this] { reject(); });
        connect(save, &QPushButton::clicked, this, saveCopy);
        connect(list, &QTreeWidget::currentItemChanged, this, [this] { select(); });
        connect(editor, &QLineEdit::textChanged, this, [this](const QString &text) { edit(text); });
        connect(search, &QLineEdit::textChanged, this, [this] { filter(); });
        connect(list, &QTreeWidget::itemActivated, this, [this] { editor->setFocus(); editor->selectAll(); });
        filter();
        updateSummary();
        if (originals.isEmpty()) {
            info->setText("В документе нет доступных текстовых фрагментов. "
                          "Добавить колонтитул можно на вкладке «Вставка».");
            search->setEnabled(false);
        }
        list->setFocus();
    }
};
