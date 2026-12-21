#pragma once
#include "document.h"
#include "office.h"

// Review operations run against a private package. Keeping the package in
// each undo step also preserves Word's revision IDs, dates and unknown XML.
class ReviewSession {
    struct Frame {
        QByteArray bytes;
        Array changes;
    };
    Worker &worker;
    QVector<Frame> frames;
    int position = 0;
    bool truncated = false;

public:
    ReviewSession(Worker &worker, Engine &document) : worker(worker) {
        frames.append(Frame{document.output("original"),
                            document.request({{"op", "review_changes"}}).toArray()});
    }
    const Array &changes() const { return frames.at(position).changes; }
    bool dirty() const { return truncated || position != 0; }
    bool canUndo() const { return position > 0; }
    bool canRedo() const { return position + 1 < frames.size(); }
    void undo() {
        if (canUndo())
            --position;
    }
    void redo() {
        if (canRedo())
            ++position;
    }
    void apply(const Obj &request) { applySeries(Array{request}); }
    void applySeries(const Array &requests) {
        if (requests.isEmpty())
            return;
        Frame next;
        worker.run([&](Engine &) {
            Engine draft;
            draft.openBytes(frames.at(position).bytes);
            for (const auto &request : requests)
                next.changes = draft.request(request.toObject()).toArray();
            next.bytes = draft.output("original");
        });
        // Only a successful operation invalidates redo. Keep at least the
        // previous state even when a single package exceeds the budget.
        ++position;
        frames.resize(position);
        frames.append(std::move(next));
        qint64 size = 0;
        for (const auto &frame : qAsConst(frames))
            size += frame.bytes.size();
        while (position > 1 && (position > 50 || size > (64 << 20))) {
            size -= frames.first().bytes.size();
            frames.removeFirst();
            --position;
            truncated = true;
        }
    }
    void saveCopy(const QString &name, const QString &source) const {
        if (!source.isEmpty() && QFileInfo(source) == QFileInfo(name))
            throw QString("Укажите новое имя файла для копии с исправлениями.");
        writeBytes(name, frames.at(position).bytes);
    }
};

// The editor's offsets are UTF-16. The core expects Unicode scalar offsets
// in the original direct body paragraph, excluding tables.
inline Obj reviewRange(const QTextCursor &cursor, bool imported) {
    auto doc = cursor.document();
    auto block = doc->findBlock(cursor.selectionStart());
    const auto text = block.text();
    if (cursor.hasComplexSelection() || cursor.currentTable() ||
        cursor.selectionEnd() > block.position() + text.size() ||
        text.contains(QChar::ObjectReplacementCharacter) || text.contains(QChar::LineSeparator))
        throw QString("Выберите фрагмент одного обычного абзаца вне таблицы.");
    int index = block.blockFormat().intProperty(paragraph::Source) - 1;
    if (!imported) {
        index = 0;
        for (auto it = doc->rootFrame()->begin(); !it.atEnd() && it.currentBlock() != block; ++it)
            if (it.currentBlock().isValid())
                ++index;
    }
    if (index < 0)
        throw QString("Нельзя сопоставить этот абзац с исходным документом.");
    auto offset = [&](int pos) { return text.left(pos - block.position()).toUcs4().size(); };
    return {{"paragraph", index}, {"from", text}, {"start", offset(cursor.selectionStart())},
            {"end", offset(cursor.selectionEnd())}};
}

// Compare with the saved source, not a reconstruction of the current
// document. Every changed block must be representable as one text edit.
// A paragraph with hidden Word run boundaries is rejected by the core.
inline Array typedChanges(const WordSnapshot &before, const WordSnapshot &after) {
    const QString unsupported = "Для записи исправлений измените только текст обычных абзацев. "
                                "Изменения структуры, оформления и объектов не поддерживаются.";
    auto patches = before.changes(after);
    if (!patches)
        throw unsupported;
    for (int i = 0; i < before.blocks.size(); ++i) {
        const auto &a = before.blocks.at(i);
        const auto &b = after.blocks.at(i);
        if (a.paragraph != b.paragraph || a.defaultFont != b.defaultFont ||
            (a.formats != b.formats && !b.formats.isEmpty()))
            throw unsupported;
        if (a.pieces != b.pieces &&
            (a.list >= 0 || !a.links.isEmpty() || !a.comments.isEmpty() || !b.links.isEmpty() ||
             !b.comments.isEmpty()))
            throw unsupported;
    }
    Array changes;
    for (const auto &entry : *patches) {
        const auto patch = entry.toObject();
        if (patch["op"] != "patch_text" || patch.contains("fragments"))
            throw unsupported;
        const auto from = patch["from"].toString();
        const auto oldText = from.toUcs4();
        const auto newText = patch["text"].toString().toUcs4();
        int prefix = 0, suffix = 0;
        int limit = qMin(oldText.size(), newText.size());
        while (prefix < limit && oldText.at(prefix) == newText.at(prefix))
            ++prefix;
        while (prefix + suffix < limit &&
               oldText.at(oldText.size() - 1 - suffix) == newText.at(newText.size() - 1 - suffix))
            ++suffix;
        int length = newText.size() - prefix - suffix;
        auto replacement = length ? QString::fromUcs4(newText.constData() + prefix, length) : QString("");
        changes.append(Obj{{"paragraph", patch["paragraph"]}, {"from", from}, {"start", prefix},
                           {"end", oldText.size() - suffix}, {"text", replacement}, {"single_run", true}});
    }
    if (changes.isEmpty())
        throw QString("Нет изменений текста по сравнению с сохранённым документом.");
    return changes;
}

inline Array trackedRequests(const Array &changes, const QString &author) {
    Array requests;
    for (const auto &item : changes) {
        auto change = item.toObject();
        change["author"] = author;
        requests.append(Obj{{"op", "track_change"}, {"change", change}});
    }
    return requests;
}

class ReviewDialog : public QDialog {
    OfficeWindow *window;
    ReviewSession &session;
    bool editable;
    QTreeWidget *list = new QTreeWidget;
    QTextEdit *preview = new QTextEdit;
    QLineEdit *filter = new QLineEdit;
    QLabel *summary = new QLabel;
    QPushButton *undo, *redo, *approve, *rejectOne, *approveAll, *rejectAll, *save;
    bool canDecideAll = false;

    Obj selected() const {
        auto item = list->currentItem();
        return item ? session.changes().at(item->data(0, Qt::UserRole).toInt()).toObject() : Obj{};
    }
    void select() {
        auto change = selected();
        preview->setPlainText(change["text"].toString());
        const bool ok = editable && change["supported"].toBool();
        approve->setEnabled(ok);
        rejectOne->setEnabled(ok);
        if (!change.isEmpty() && !change["supported"].toBool())
            summary->setText("Сложное исправление доступно только для просмотра.");
        else
            summary->setText(QString("Показано %1 из %2").arg(list->topLevelItemCount())
                                                       .arg(session.changes().size()));
    }
    void refresh(int row = 0) {
        QSignalBlocker guard(list);
        list->clear();
        const auto &changes = session.changes();
        const auto query = filter->text().trimmed();
        canDecideAll = editable && query.isEmpty() && !changes.isEmpty();
        for (int i = 0; i < changes.size(); ++i) {
            const auto change = changes.at(i).toObject();
            const auto author = change["author"].toString();
            const auto text = change["text"].toString();
            canDecideAll = canDecideAll && change["supported"].toBool();
            if (!author.contains(query, Qt::CaseInsensitive) && !text.contains(query, Qt::CaseInsensitive))
                continue;
            const auto paragraph = change["paragraph"];
            const auto kind = change["kind"].toString();
            const bool insertion = kind == "insert";
            auto item = new QTreeWidgetItem(list);
            item->setData(0, Qt::UserRole, i);
            item->setText(0, insertion ? "Вставка" : kind == "delete" ? "Удаление" : "Другое");
            item->setForeground(0, QColor(insertion ? "#137457" : "#b62937"));
            item->setText(1, paragraph.isDouble() ? QString::number(paragraph.toInt() + 1) : "—");
            item->setText(2, author);
            item->setText(3, text.left(200).simplified());
            item->setText(4, change["date"].toString());
            if (!change["supported"].toBool())
                item->setIcon(0, glyph("eye"));
        }
        if (list->topLevelItemCount())
            list->setCurrentItem(list->topLevelItem(qBound(0, row, list->topLevelItemCount() - 1)));
        select();
        approveAll->setEnabled(canDecideAll);
        rejectAll->setEnabled(canDecideAll);
        undo->setEnabled(session.canUndo());
        redo->setEnabled(session.canRedo());
        save->setEnabled(session.dirty());
    }
    void decide(bool accept, bool all) {
        auto change = selected();
        if (!editable || (all ? !canDecideAll : !change["supported"].toBool()))
            return;
        Obj command{{"op", "review_decision"}, {"accept", accept}};
        if (!all)
            command["id"] = change.value("id");
        int row = list->indexOfTopLevelItem(list->currentItem());
        if (window->attempt([&] { session.apply(command); }))
            refresh(row);
    }
    void reject() override {
        if (!session.dirty() ||
            QMessageBox::question(this, "Исправления", "Закрыть без сохранения исправлений в копии?",
                                  QMessageBox::Discard | QMessageBox::Cancel, QMessageBox::Cancel)
                == QMessageBox::Discard)
            QDialog::reject();
    }

public:
    ReviewDialog(OfficeWindow *parent, ReviewSession &session, bool editable, Action saveCopy)
        : QDialog(parent), window(parent), session(session), editable(editable) {
        setWindowTitle("Исправления Word");
        resize(820, 490);
        auto layout = new QVBoxLayout(this);
        auto info = new QLabel(editable ? "Решения и новые исправления сохраняются в отдельный файл. "
                                          "Открытый документ и его история останутся без изменений."
                                        : "Документ доступен только для чтения.");
        info->setWordWrap(true);
        layout->addWidget(info);
        auto top = row();
        layout->addLayout(top);
        filter->setPlaceholderText("Найти по автору или тексту исправления");
        filter->setClearButtonEnabled(true);
        top->addWidget(filter, 1);
        auto add = [this](QHBoxLayout *line, QString icon, QString title, Action run) {
            auto button = new QPushButton(glyph(icon), title);
            button->setAutoDefault(false);
            line->addWidget(button);
            connect(button, &QPushButton::clicked, this, run);
            return button;
        };
        undo = add(top, "undo-2", "Отменить", [this] { this->session.undo(); refresh(); });
        redo = add(top, "redo-2", "Повторить", [this] { this->session.redo(); refresh(); });
        undo->setShortcut(QKeySequence::Undo);
        redo->setShortcut(QKeySequence("Ctrl+Y"));
        list->setObjectName("reviewList");
        list->setRootIsDecorated(false);
        list->setAlternatingRowColors(true);
        list->setUniformRowHeights(true);
        list->setHeaderLabels({"Правка", "Абзац", "Автор", "Фрагмент", "Дата"});
        list->header()->setStretchLastSection(false);
        list->header()->setSectionResizeMode(3, QHeaderView::Stretch);
        list->setColumnWidth(1, 70);
        list->setColumnWidth(2, 150);
        list->setColumnWidth(4, 176);
        layout->addWidget(list, 2);
        layout->addWidget(summary);
        preview->setReadOnly(true);
        preview->setPlaceholderText("Нет выбранных исправлений");
        layout->addWidget(preview, 1);
        auto actions = row();
        layout->addLayout(actions);
        approve = add(actions, "check", "Принять", [this] { decide(true, false); });
        rejectOne = add(actions, "x", "Отклонить", [this] { decide(false, false); });
        actions->addStretch();
        approveAll = add(actions, "file-check-2", "Принять все", [this] { decide(true, true); });
        rejectAll = add(actions, "rotate-ccw", "Отклонить все", [this] { decide(false, true); });
        auto bottom = row();
        layout->addLayout(bottom);
        bottom->addStretch();
        save = add(bottom, "save", "Сохранить копию…", saveCopy);
        add(bottom, "x", "Закрыть", [this] { reject(); });
        connect(list, &QTreeWidget::currentItemChanged, this, [this] { select(); });
        connect(filter, &QLineEdit::textChanged, this, [this] { refresh(); });
        refresh();
        list->setFocus();
    }
};
