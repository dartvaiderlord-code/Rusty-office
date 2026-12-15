#include "office.h"
#include "document.h"

// A proxy provides lossless zoom, including mixed-size runs, without changing
// document formatting or polluting the undo stack.
class Paper : public QGraphicsView {
    QGraphicsScene canvas;

public:
    QTextEdit *edit = new QTextEdit;
    Paper() {
        setScene(&canvas);
        setFrameShape(NoFrame);
        setAlignment(Qt::AlignHCenter | Qt::AlignTop);
        setBackgroundBrush(QColor("#e9edf3"));
        edit->setObjectName("editor");
        edit->setStyleSheet("QTextEdit#editor { background:white; border:1px solid #d5dce5; color:#1b2636; "
                            "selection-background-color:#bfd8fc; selection-color:#182331; }");
        edit->setAcceptRichText(false);
        edit->setPlaceholderText("Начните вводить текст…");
        edit->setFixedWidth(794);
        edit->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        edit->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        edit->document()->setDocumentMargin(75);
        edit->document()->setDefaultFont(QFont("Liberation Sans", 12));
        edit->setMinimumHeight(1123);
        canvas.addWidget(edit);
        connect(edit->document()->documentLayout(), &QAbstractTextDocumentLayout::documentSizeChanged, this,
                [this](QSizeF size) {
                    edit->setFixedHeight(qMax(1123, qCeil(size.height()) + 5));
                    canvas.setSceneRect(-22, -18, 838, edit->height() + 38);
                });
        connect(edit, &QTextEdit::cursorPositionChanged, this, [this] { reveal(); });
        canvas.setSceneRect(-22, -18, 838, 1161);
    }
    void reveal() { ensureVisible(edit->cursorRect(), 26, 30); }
    void focusEditor() {
        setFocus();
        edit->setFocus();
    }
};

class Blue : public OfficeWindow {
    Paper *paper = new Paper;
    QTextEdit *edit = paper->edit;
    QFontComboBox *family = new QFontComboBox;
    QComboBox *size = new QComboBox;
    QToolButton *bold, *italic, *underline, *strike;
    QMap<Qt::AlignmentFlag, QToolButton *> alignButtons;
    QTimer countWords;
    Obj metadata;
    QByteArray hash;
    bool imported = false;
    QWidget *findBar = new QWidget;
    QLineEdit *needle = new QLineEdit;
    QLineEdit *replacement = new QLineEdit;
    QLabel *warning = new QLabel;
    void history(bool redo) override {
        if (redo)
            edit->redo();
        else
            edit->undo();
    }
    void scale(int v) override {
        paper->setTransform(QTransform::fromScale(v / 100., v / 100.));
        paper->reveal();
    }
    bool needsCopy() const override { return imported && modified; }
    void loadDocument(const QString &name) override {
        WordData data;
        worker.run([&](Engine &current) {
            Engine next;
            data = readWord(next, name);
            current = std::move(next);
        });
        hash = data.hash;
        metadata = data.info;
        imported = !name.isEmpty();
        edit->setReadOnly(metadata["read_only"].toBool());
        displayWord(edit->document(), data);
        edit->moveCursor(QTextCursor::Start);
        warning->setVisible(imported);
        warning->setText(edit->isReadOnly() ? "Документ защищён от изменений."
                                            : "Упрощённое отображение DOCX. Изменения сохраняются в копию. "
                                              "Рисунки, поля и часть оформления могут не сохраниться.");
        state->setText(edit->isReadOnly() ? "Только чтение" : "DOCX    •    A4");
        paper->verticalScrollBar()->setValue(paper->verticalScrollBar()->minimum());
        paper->focusEditor();
        sync();
    }
    void build(Engine &engine, const Array &edits) {
        engine.open({}, "docx");
        engine.request({{"op", "word"}, {"edits", edits}});
    }
    void storeDocument(const QString &name) override {
        if (!modified && !path.isEmpty()) {
            if (name != path)
                worker.run([&](Engine &current) { current.save(name); });
            return;
        }
        if (edit->isReadOnly())
            throw QString("Документ защищён от изменений.");
        const auto edits = wordEdits(edit->document(), metadata);
        worker.run([&](Engine &current) {
            Engine next;
            build(next, edits);
            auto result = QCryptographicHash::hash(next.output("original"), QCryptographicHash::Sha256);
            if (name == path && !hash.isEmpty()) {
                QFile original(name);
                QCryptographicHash check(QCryptographicHash::Sha256);
                if (!original.open(QIODevice::ReadOnly) || !check.addData(&original) ||
                    check.result() != hash)
                    throw QString("Файл изменился на диске. Сохраните изменения под другим именем.");
            }
            next.save(name);
            hash = result;
            current = std::move(next);
        });
        imported = false;
        warning->hide();
        edit->document()->setModified(false);
    }
    QByteArray render(const QString &format, int page = 0) {
        auto edits = modified ? wordEdits(edit->document(), metadata) : Array{};
        QByteArray data;
        worker.run([&](Engine &current) {
            Engine temp;
            if (!edits.isEmpty())
                build(temp, edits);
            auto &doc = edits.isEmpty() ? current : temp;
            data = doc.output(format, page);
        });
        return data;
    }
    void preview() {
        QDialog dlg(this);
        dlg.setWindowTitle("Предварительный просмотр");
        dlg.resize(850, 780);
        auto box = new QVBoxLayout(&dlg);
        auto area = new QScrollArea;
        auto page = new QLabel;
        area->setWidget(page);
        area->setAlignment(Qt::AlignHCenter | Qt::AlignTop);
        box->addWidget(area);
        auto line = row();
        box->addLayout(line);
        auto prev = new QPushButton("Назад"), next = new QPushButton("Далее");
        auto info = new QLabel;
        line->addStretch();
        line->addWidget(prev);
        line->addWidget(info);
        line->addWidget(next);
        line->addStretch();
        auto edits = modified ? wordEdits(edit->document(), metadata) : Array{};
        int index = 0, total = 0;
        worker.run([&](Engine &current) {
            Engine temp;
            if (!edits.isEmpty())
                build(temp, edits);
            total = (edits.isEmpty() ? current : temp).request({{"op", "pages"}}).toInt();
        });
        auto showPage = [&](int n) {
            QPixmap image;
            if (!image.loadFromData(render("png", n)))
                throw QString("Нет изображения страницы.");
            index = n;
            page->setPixmap(image.scaledToWidth(750, Qt::SmoothTransformation));
            page->adjustSize();
            area->verticalScrollBar()->setValue(0);
            info->setText(QString("   %1 из %2   ").arg(n + 1).arg(total));
            prev->setEnabled(n > 0);
            next->setEnabled(n + 1 < total);
        };
        connect(prev, &QPushButton::clicked, &dlg, [&] { attempt([&] { showPage(index - 1); }); });
        connect(next, &QPushButton::clicked, &dlg, [&] { attempt([&] { showPage(index + 1); }); });
        showPage(0);
        dlg.exec();
    }
    void exportPdf() {
        auto name = destination("pdf");
        if (name.isEmpty())
            return;
        writeBytes(name, render("pdf"));
        message("PDF сохранён");
    }
    void sync() {
        auto font = edit->currentFont();
        QSignalBlocker guard(family);
        family->setCurrentFont(font);
        size->setEditText(QString::number(font.pointSizeF() > 0 ? font.pointSizeF() : 12, 'g', 3));
        bold->setChecked(font.bold());
        italic->setChecked(font.italic());
        underline->setChecked(font.underline());
        strike->setChecked(font.strikeOut());
        for (auto it = alignButtons.begin(); it != alignButtons.end(); ++it)
            it.value()->setChecked(edit->alignment() & it.key());
    }
    void apply(QTextCharFormat fmt) {
        if (edit->isReadOnly())
            return;
        edit->mergeCurrentCharFormat(fmt);
        paper->focusEditor();
        sync();
    }
    void preset(int points, QString color, bool strong) {
        if (edit->isReadOnly())
            return;
        auto c = edit->textCursor();
        if (!c.hasSelection())
            c.select(QTextCursor::BlockUnderCursor);
        QTextCharFormat fmt;
        fmt.setFontPointSize(points);
        fmt.setFontWeight(strong ? QFont::Bold : QFont::Normal);
        fmt.setForeground(QColor(color));
        if (c.hasSelection())
            c.mergeCharFormat(fmt);
        else
            apply(fmt);
        sync();
    }
    void list(QTextListFormat::Style type) {
        if (edit->isReadOnly())
            return;
        auto c = edit->textCursor();
        auto old = c.currentList();
        if (old && old->format().style() == type)
            old->remove(c.block());
        else
            c.createList(type);
        edit->setTextCursor(c);
    }
    void table() {
        if (edit->isReadOnly() || edit->textCursor().currentTable())
            return;
        QDialog dlg(this);
        dlg.setWindowTitle("Вставка таблицы");
        auto form = new QFormLayout(&dlg);
        auto rows = new QSpinBox, cols = new QSpinBox;
        rows->setRange(1, 500);
        rows->setValue(4);
        cols->setRange(1, 20);
        cols->setValue(3);
        form->addRow("Строки", rows);
        form->addRow("Столбцы", cols);
        auto buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
        form->addRow(buttons);
        connect(buttons, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
        connect(buttons, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
        if (dlg.exec() == QDialog::Accepted)
            edit->textCursor().insertTable(rows->value(), cols->value(), tableStyle());
    }
    void showFind() {
        findBar->show();
        if (edit->textCursor().hasSelection())
            needle->setText(edit->textCursor().selectedText());
        needle->setFocus();
        needle->selectAll();
    }
    void find() {
        if (needle->text().isEmpty())
            return;
        if (!edit->find(needle->text())) {
            edit->moveCursor(QTextCursor::Start);
            if (!edit->find(needle->text()))
                message("Совпадений нет");
        }
        paper->reveal();
    }
    void findTools() {
        auto line = row(findBar, 6);
        line->setContentsMargins(15, 6, 15, 6);
        needle->setPlaceholderText("Найти");
        replacement->setPlaceholderText("Заменить на");
        line->addWidget(needle);
        line->addWidget(replacement);
        auto next = new QPushButton("Найти далее"), replace = new QPushButton("Заменить");
        line->addWidget(next);
        line->addWidget(replace);
        connect(next, &QPushButton::clicked, this, [this] { find(); });
        connect(needle, &QLineEdit::returnPressed, this, [this] { find(); });
        connect(replace, &QPushButton::clicked, this, [this] {
            auto c = edit->textCursor();
            if (!edit->isReadOnly() && c.hasSelection() &&
                c.selectedText().compare(needle->text(), Qt::CaseInsensitive) == 0)
                c.insertText(replacement->text());
            find();
        });
        auto close = [this] {
            findBar->hide();
            paper->focusEditor();
        };
        button(line, "x", "Закрыть поиск", close);
        shortcut(QKeySequence::Find, [this] { showFind(); });
        shortcut(QKeySequence("Ctrl+H"), [this] {
            showFind();
            replacement->setFocus();
        });
        shortcut(Qt::Key_Escape, close);
        body->addWidget(findBar);
        findBar->hide();
    }
    void tools() {
        auto home = tab("Главная");
        clipboardGroup(home, [this] { edit->paste(); }, [this] { edit->cut(); }, [this] { edit->copy(); });
        auto font = group(home, "Шрифт");
        auto line = row();
        font->addLayout(line);
        family->setFixedWidth(156);
        family->setFontFilters(QFontComboBox::ScalableFonts);
        line->addWidget(family);
        connect(family, &QFontComboBox::currentFontChanged, this, [this](QFont f) {
            QTextCharFormat fmt;
            fmt.setFontFamily(f.family());
            apply(fmt);
        });
        size->setEditable(true);
        size->addItems(
            {"8", "9", "10", "11", "12", "14", "16", "18", "20", "22", "24", "28", "36", "48", "72"});
        size->setFixedWidth(63);
        size->setValidator(new QIntValidator(1, 500, size));
        line->addWidget(size);
        auto changeSize = [this] {
            int points = size->currentText().toInt();
            if (points >= 1 && points <= 500) {
                QTextCharFormat f;
                f.setFontPointSize(points);
                apply(f);
            }
        };
        connect(size->lineEdit(), &QLineEdit::returnPressed, this, changeSize);
        connect(size, QOverload<int>::of(&QComboBox::activated), this, changeSize);
        auto r = row();
        font->addLayout(r);
        bold = button(
            r, "bold", "Полужирный (Ctrl+B)",
            [this] {
                QTextCharFormat f;
                f.setFontWeight(bold->isChecked() ? QFont::Bold : QFont::Normal);
                apply(f);
            },
            false, true);
        italic = button(
            r, "italic", "Курсив (Ctrl+I)",
            [this] {
                QTextCharFormat f;
                f.setFontItalic(italic->isChecked());
                apply(f);
            },
            false, true);
        underline = button(
            r, "underline", "Подчёркнутый (Ctrl+U)",
            [this] {
                QTextCharFormat f;
                f.setFontUnderline(underline->isChecked());
                apply(f);
            },
            false, true);
        strike = button(
            r, "strikethrough", "Зачёркнутый",
            [this] {
                QTextCharFormat f;
                f.setFontStrikeOut(strike->isChecked());
                apply(f);
            },
            false, true);
        button(
            r, "palette", "Цвет текста",
            [this] {
                auto color = QColorDialog::getColor(edit->textColor(), this, "Цвет текста");
                if (color.isValid()) {
                    QTextCharFormat f;
                    f.setForeground(color);
                    apply(f);
                }
            },
            false, false, "#c53746");
        button(r, "eraser", "Очистить оформление", [this] {
            if (!edit->isReadOnly())
                edit->setCurrentCharFormat({});
        });
        shortcut(QKeySequence::Bold, [this] { bold->click(); });
        shortcut(QKeySequence::Italic, [this] { italic->click(); });
        shortcut(QKeySequence::Underline, [this] { underline->click(); });
        auto para = group(home, "Абзац");
        r = row();
        para->addLayout(r);
        button(r, "list", "Маркеры", [this] { list(QTextListFormat::ListDisc); });
        button(r, "list-ordered", "Нумерация", [this] { list(QTextListFormat::ListDecimal); });
        auto spacing = new QComboBox;
        spacing->addItems({"1,0", "1,15", "1,5", "2,0"});
        spacing->setToolTip("Межстрочный интервал");
        spacing->setFixedWidth(65);
        r->addWidget(spacing);
        connect(spacing, QOverload<int>::of(&QComboBox::activated), this, [this](int i) {
            if (edit->isReadOnly())
                return;
            QTextBlockFormat fmt;
            fmt.setLineHeight(QList<int>{100, 115, 150, 200}.at(i), QTextBlockFormat::ProportionalHeight);
            edit->textCursor().mergeBlockFormat(fmt);
            paper->focusEditor();
        });
        r = row();
        para->addLayout(r);
        auto align = [&](Qt::AlignmentFlag a, QString icon, QString text, QString key) {
            alignButtons[a] = button(
                r, icon, text,
                [this, a] {
                    if (!edit->isReadOnly())
                        edit->setAlignment(a);
                    sync();
                },
                false, true);
            shortcut(QKeySequence(key), [this, a] { alignButtons[a]->click(); });
        };
        align(Qt::AlignLeft, "align-left", "По левому краю", "Ctrl+L");
        align(Qt::AlignHCenter, "align-center", "По центру", "Ctrl+E");
        align(Qt::AlignRight, "align-right", "По правому краю", "Ctrl+R");
        align(Qt::AlignJustify, "align-justify", "По ширине", "Ctrl+J");
        auto styles = group(home, "Стили");
        r = row();
        styles->addLayout(r);
        auto style = [&](QString text, int points, QString color, bool strong) {
            auto btn = button(r, "type", text, [=] { preset(points, color, strong); });
            btn->setToolButtonStyle(Qt::ToolButtonTextOnly);
            btn->setFixedSize(text == "Подзаголовок" ? 132 : 108, 51);
            btn->setStyleSheet(
                QString("QToolButton { font-size:%1px; color:%2; border-color:#dbe2eb; font-weight:%3; }")
                    .arg(qMin(17, points + 2))
                    .arg(color)
                    .arg(strong ? "bold" : "normal"));
        };
        style("Обычный", 12, "#192836", false);
        style("Заголовок", 22, accent, true);
        style("Подзаголовок", 14, "#506788", false);
        button(group(home, "Правка"), "search", "Найти", [this] { showFind(); }, true);
        button(group(home, "Экспорт"), "file-down", "PDF", [this] { exportPdf(); }, true);
        auto insert = tab("Вставка");
        button(group(insert, "Таблицы"), "table-2", "Таблица", [this] { table(); }, true);
        button(
            group(insert, "Текст"), "calendar-days", "Дата",
            [this] {
                if (!edit->isReadOnly())
                    edit->insertPlainText(QDate::currentDate().toString("dd.MM.yyyy"));
            },
            true);
        auto view = tab("Вид");
        button(group(view, "Документ"), "book-open", "Предпросмотр", [this] { preview(); }, true);
        viewGroup(view);
        fileAction("book-open", "Предварительный просмотр", QKeySequence("Ctrl+P"), [this] { preview(); });
        fileAction("file-down", "Экспорт в PDF…", {}, [this] { exportPdf(); });
    }

public:
    Blue() : OfficeWindow("Blue") {
        tools();
        findTools();
        warning->setStyleSheet("background:#fff4d8; color:#59451c; padding:6px 16px; font-size:13px;");
        warning->setWordWrap(true);
        body->addWidget(warning);
        body->addWidget(paper, 1);
        connect(edit, &QTextEdit::currentCharFormatChanged, this, [this] { sync(); });
        connect(edit, &QTextEdit::cursorPositionChanged, this, [this] { sync(); });
        connect(edit->document(), &QTextDocument::modificationChanged, this, [this](bool on) { dirty(on); });
        connect(edit, &QTextEdit::undoAvailable, undoButton, &QToolButton::setEnabled);
        connect(edit, &QTextEdit::redoAvailable, redoButton, &QToolButton::setEnabled);
        undoButton->setEnabled(false);
        redoButton->setEnabled(false);
        countWords.setSingleShot(true);
        connect(edit, &QTextEdit::textChanged, this, [this] { countWords.start(240); });
        connect(&countWords, &QTimer::timeout, this, [this] {
            int count = 0;
            auto text = edit->toPlainText();
            bool previous = false;
            for (QChar c : text) {
                if (!c.isSpace() && !previous)
                    ++count;
                previous = !c.isSpace();
            }
            detail->setText(QString("Слов   %1      •      Знаков   %2").arg(count).arg(text.size()));
        });
        countWords.start(0);
    }
    friend class BlueTest;
};

#ifdef OFFICE_TEST
#include "test.cpp"
#else
int main(int argc, char **argv) {
    QApplication::setAttribute(Qt::AA_EnableHighDpiScaling);
    QApplication app(argc, argv);
    configureApp(app, "Blue");
    Blue window;
    window.start(app.arguments().value(1));
    return app.exec();
}
#endif
