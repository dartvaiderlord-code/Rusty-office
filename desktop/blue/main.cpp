#include "office.h"
#include "document.h"
#include "equation.h"

#include "clipboard.h"

class MathClipboard : public QMimeData {
public:
    QTextDocumentFragment fragment;
    explicit MathClipboard(const QTextCursor &cursor) : fragment(cursor) {
        auto text = cursor.selectedText();
        for (int i = text.size() - 1; i >= 0; --i) {
            if (text[i] != QChar::ObjectReplacementCharacter)
                continue;
            auto at = cursor;
            at.setPosition(cursor.selectionStart() + i);
            auto found = equations::nearby(at);
            if (!found.isNull())
                text.replace(i, 1, found.charFormat().stringProperty(equations::Source));
        }
        setText(text.replace(QChar::ParagraphSeparator, '\n'));
    }
};

class TextEditor : public QTextEdit {
    QMimeData *createMimeDataFromSelection() const override {
        auto cursor = textCursor();
        if (!cursor.hasComplexSelection() &&
            cursor.selectedText().contains(QChar::ObjectReplacementCharacter))
            return new MathClipboard(cursor);
        return QTextEdit::createMimeDataFromSelection();
    }
    void mouseDoubleClickEvent(QMouseEvent *event) override {
        auto found = equations::nearby(cursorForPosition(event->pos()));
        if (!isReadOnly() && !found.isNull() && editEquation) {
            editEquation(found);
            return;
        }
        QTextEdit::mouseDoubleClickEvent(event);
    }

    void insertFromMimeData(const QMimeData *data) override {
        if (isReadOnly() || !data)
            return;
        if (auto local = dynamic_cast<const MathClipboard *>(data)) {
            if (textCursor().currentTable())
                plainPaste();
            else
                textCursor().insertFragment(local->fragment);
            return;
        }
        ClipboardDocument source;
        if (!data->hasHtml() || !source.load(data->html())) {
            if (data->hasText() && !data->text().isEmpty())
                insertPlainText(data->text());
            return;
        }
        if (source.toPlainText().remove(QChar::ObjectReplacementCharacter).isEmpty())
            return;
        auto cursor = textCursor();
        cursor.beginEditBlock();
        cursor.removeSelectedText();
        for (auto block = source.begin(); block.isValid(); block = block.next()) {
            QTextBlockFormat paragraph;
            paragraph.setAlignment(block.blockFormat().alignment());
            if (block != source.begin())
                cursor.insertBlock(paragraph);
            else if (cursor.block().length() == 1)
                cursor.mergeBlockFormat(paragraph);
            for (auto it = block.begin(); !it.atEnd(); ++it) {
                auto fragment = it.fragment();
                auto f = fragment.charFormat();
                if (f.isImageFormat())
                    continue;
                QTextCharFormat style;
                style.setFontWeight(f.fontWeight());
                style.setFontItalic(f.fontItalic());
                style.setFontUnderline(f.fontUnderline());
                style.setFontStrikeOut(f.fontStrikeOut());
                style.setVerticalAlignment(f.verticalAlignment());
                if (f.foreground().style() == Qt::SolidPattern)
                    style.setForeground(f.foreground());
                if (f.background().color() == QColor(Qt::yellow))
                    style.setBackground(Qt::yellow);
                if (!f.fontFamily().isEmpty() && f.fontFamily().size() <= 100)
                    style.setFontFamily(f.fontFamily());
                auto points = f.fontPointSize();
                if (points <= 0 && f.hasProperty(QTextFormat::FontPixelSize))
                    points = f.intProperty(QTextFormat::FontPixelSize) * .75;
                if (points > 0)
                    style.setFontPointSize(qBound(1., points, 500.));
                cursor.insertText(fragment.text().remove(QChar::ObjectReplacementCharacter), style);
            }
        }
        cursor.endEditBlock();
        setTextCursor(cursor);
    }

    void keyPressEvent(QKeyEvent *event) override {
        if (event->modifiers() == Qt::ControlModifier &&
            (event->key() == Qt::Key_Return || event->key() == Qt::Key_Enter)) {
            pageBreak(true);
            return;
        }
        if (event->matches(QKeySequence::InsertParagraphSeparator) &&
            (textCursor().blockFormat().pageBreakPolicy() & QTextFormat::PageBreak_AlwaysBefore) &&
            !textCursor().currentList()) {
            // Enter after a page start should not start yet another page.
            pageBreak(false, true);
            return;
        }
        QTextEdit::keyPressEvent(event);
    }
    void resizeEvent(QResizeEvent *event) override {
        QTextEdit::resizeEvent(event);
        layoutPages();
    }

    void contextMenuEvent(QContextMenuEvent *event) override {
        std::unique_ptr<QMenu> menu(buildMenu(event->pos()));
        menu->exec(event->globalPos());
    }

    void paintEvent(QPaintEvent *event) override {
        QTextEdit::paintEvent(event);
        QPainter p(viewport());
        if (paginated) {
            auto setup = documentPage(document());
            int count = document()->pageCount();
            int gap = qBound(0,
                             qFloor(qMin(document()->rootFrame()->frameFormat().topMargin(),
                                         document()->rootFrame()->frameFormat().bottomMargin())) -
                                 2,
                             8);
            int first = qMax(1, event->rect().top() / pageHeight);
            int last = qMin(count, event->rect().bottom() / pageHeight + 1);
            for (int page = first; page <= last; ++page) {
                int y = page * pageHeight;
                if (page < count) {
                    p.fillRect(0, y - gap, viewport()->width(), gap * 2, QColor("#e9edf3"));
                    p.setPen(QColor("#c1ccdb"));
                    p.drawLine(0, y - gap, viewport()->width(), y - gap);
                    p.drawLine(0, y + gap, viewport()->width(), y + gap);
                }
                if (setup["page_numbers"].toBool() &&
                    document()->rootFrame()->frameFormat().bottomMargin() > 38) {
                    p.setPen(QColor("#63748b"));
                    p.drawText(0, y - 37, viewport()->width() - 36, 20, Qt::AlignRight,
                               QString("Стр. %1 / %2").arg(page).arg(count));
                }
            }
            return;
        }
        p.setPen(QPen(QColor("#4077b4"), 1, Qt::DashLine));
        for (auto b = cursorForPosition(event->rect().topLeft()).block(); b.isValid(); b = b.next()) {
            auto rect = cursorRect(QTextCursor(b));
            if (rect.top() > event->rect().bottom())
                break;
            if (b.blockFormat().pageBreakPolicy() & QTextFormat::PageBreak_AlwaysBefore) {
                p.drawLine(4, rect.top(), viewport()->width() - 4, rect.top());
                p.drawText(7, rect.top() + 14, "↳");
            }
        }
    }

public:
    std::function<void(QTextCursor)> editEquation;
    bool paginated = QSettings().value("view/pages", true).toBool();
    int pageHeight = 1123;
    void layoutPages() {
        QSizeF size(qMax(1, viewport()->width()), paginated ? pageHeight : -1);
        if (document()->pageSize() != size)
            document()->setPageSize(size);
        viewport()->update();
    }
    int currentPage() const {
        return 1 + qMax(0, cursorRect().center().y() + verticalScrollBar()->value()) / pageHeight;
    }
    QMenu *buildMenu(QPoint pos) {
        auto menu = createStandardContextMenu(pos);
        auto found = equations::nearby(cursorForPosition(pos));
        if (!isReadOnly() && !found.isNull() && editEquation)
            menu->addAction("Изменить уравнение…", this, [this, found] { editEquation(found); });
        if (!isReadOnly()) {
            menu->addSeparator();
            menu->addAction(glyph("clipboard-paste"), "Вставить с оформлением     Ctrl+V", this,
                            &QTextEdit::paste)
                ->setEnabled(canPaste());
            menu->addAction(glyph("letter-text"), "Вставить без оформления     Ctrl+Shift+V", this,
                            &TextEditor::plainPaste)
                ->setEnabled(canPaste());
        }
        return menu;
    }
    void pageBreak(bool enabled, bool paragraph = false) {
        auto cursor = textCursor();
        if (isReadOnly() || cursor.currentTable() || cursor.hasComplexSelection())
            return;
        cursor.beginEditBlock();
        auto fmt = cursor.blockFormat();
        fmt.setPageBreakPolicy(enabled ? QTextFormat::PageBreak_AlwaysBefore : QTextFormat::PageBreak_Auto);
        if (enabled || paragraph)
            cursor.insertBlock(fmt);
        else
            cursor.setBlockFormat(fmt);
        cursor.endEditBlock();
        setTextCursor(cursor);
        setFocus();
    }
    void plainPaste() {
        auto text = QApplication::clipboard()->text();
        if (text.isEmpty()) {
            auto data = QApplication::clipboard()->mimeData();
            ClipboardDocument source;
            if (data && data->hasHtml() && source.load(data->html()))
                text = source.toPlainText().remove(QChar::ObjectReplacementCharacter);
        }
        if (!isReadOnly() && !text.isEmpty())
            insertPlainText(text);
    }
};

// A proxy provides lossless zoom, including mixed-size runs, without changing
// document formatting or polluting the undo stack.
class Paper : public QGraphicsView {
    QGraphicsScene canvas;

public:
    TextEditor *edit = new TextEditor;
    bool resizing = false;
    void resizePage() {
        auto size = paperSize(documentPage(edit->document())) * (96. / 25.4);
        edit->pageHeight = qRound(size.height());
        edit->setFixedWidth(qRound(size.width()));
        edit->layoutPages();
        fit(edit->document()->size());
    }
    void fit(QSizeF size) {
        if (resizing)
            return;
        QScopedValueRollback<bool> guard(resizing, true);
        int height = edit->paginated ? edit->pageHeight * qMax(1, edit->document()->pageCount()) + 2
                                     : qMax(edit->pageHeight, qCeil(size.height()) + 5);
        if (edit->height() != height)
            edit->setFixedHeight(height);
        canvas.setSceneRect(-22, -18, edit->width() + 44, edit->height() + 38);
    }
    Paper() {
        setScene(&canvas);
        setFrameShape(NoFrame);
        setAlignment(Qt::AlignHCenter | Qt::AlignTop);
        setBackgroundBrush(QColor("#e9edf3"));
        edit->setObjectName("editor");
        edit->setStyleSheet("QTextEdit#editor { background:white; border:1px solid #d5dce5; color:#1b2636; "
                            "selection-background-color:#bfd8fc; selection-color:#182331; }");
        new equations::Renderer(edit->document());
        edit->setAcceptRichText(true);
        edit->setPlaceholderText("Начните вводить текст…");
        edit->setFixedWidth(794);
        edit->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        edit->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        edit->document()->setDocumentMargin(75);
        edit->document()->setDefaultFont(QFont("Liberation Sans", 12));
        edit->setMinimumHeight(edit->pageHeight);
        canvas.addWidget(edit);
        connect(edit->document()->documentLayout(), &QAbstractTextDocumentLayout::documentSizeChanged, this,
                [this](QSizeF size) { fit(size); });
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
    TextEditor *edit = paper->edit;
    Obj activePage;
    QComboBox *family = nullptr;
    QComboBox *size = new QComboBox;
    QToolButton *bold, *italic, *underline, *strike;
    QMap<Qt::AlignmentFlag, QToolButton *> alignButtons;
    QTimer countWords;
    QToolButton *pageMode = nullptr;
    QLabel *pageLabel = new QLabel;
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
        updatePage();
        paper->verticalScrollBar()->setValue(paper->verticalScrollBar()->minimum());
        paper->focusEditor();
        sync();
    }
    void updatePage() {
        activePage = documentPage(edit->document());
        paper->resizePage();
        updateCounter();
        state->setText(edit->isReadOnly()
                           ? "Только чтение"
                           : "DOCX    •    " + activePage["paper"].toString().toUpper() +
                                 (activePage["orientation"] == "landscape" ? "    •    Альбомная" : ""));
    }
    void updateCounter() {
        pageLabel->setVisible(edit->paginated);
        if (edit->paginated)
            pageLabel->setText(
                QString("Стр. %1 из %2").arg(edit->currentPage()).arg(edit->document()->pageCount()));
    }
    void togglePages(bool on) {
        edit->paginated = on;
        pageMode->setChecked(on);
        QSettings().setValue("view/pages", on);
        paper->resizePage();
        updateCounter();
        paper->focusEditor();
        paper->reveal();
    }
    void gotoPage() {
        if (!edit->paginated)
            togglePages(true);
        bool ok = false;
        int n = QInputDialog::getInt(this, "Перейти на страницу", "Номер страницы", edit->currentPage(), 1,
                                     edit->document()->pageCount(), 1, &ok);
        if (ok) {
            int y = (n - 1) * edit->pageHeight;
            edit->setTextCursor(edit->cursorForPosition(
                {0, y + qRound(edit->document()->rootFrame()->frameFormat().topMargin()) + 1}));
            paper->focusEditor();
            paper->centerOn(edit->width() * .5,
                            y + paper->viewport()->height() * .45 / paper->transform().m11());
        }
    }
    void pageSettings() {
        if (edit->isReadOnly())
            return;
        auto settings = pageDialog(this, documentPage(edit->document()), false);
        if (!settings.isEmpty()) {
            setDocumentPage(edit->document(), settings);
            paper->focusEditor();
        }
    }
    void paragraphSettings() {
        if (edit->isReadOnly())
            return;
        auto cursor = edit->textCursor();
        auto current = cursor.blockFormat();
        QDialog dlg(this);
        dlg.setWindowTitle("Отступы и интервалы");
        auto form = new QFormLayout(&dlg);
        auto field = [&](QString label, double pixels, bool negative = false) {
            auto input = new QDoubleSpinBox;
            input->setRange(negative ? -1584 : 0, 1584);
            input->setSuffix(" пт");
            input->setValue(pixels * .75);
            form->addRow(label, input);
            return input;
        };
        auto left = field("Слева", current.leftMargin());
        auto right = field("Справа", current.rightMargin());
        auto first = field("Первая строка", current.textIndent(), true);
        auto before = field("Перед абзацем", current.topMargin());
        auto after = field("После абзаца", current.bottomMargin());
        auto buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
        form->addRow(buttons);
        connect(buttons, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
        connect(buttons, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
        if (dlg.exec() == QDialog::Accepted) {
            QTextBlockFormat format;
            format.setLeftMargin(left->value() / .75);
            format.setRightMargin(right->value() / .75);
            format.setTextIndent(first->value() / .75);
            format.setTopMargin(before->value() / .75);
            format.setBottomMargin(after->value() / .75);
            cursor.mergeBlockFormat(format);
        }
        paper->focusEditor();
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
        if (!family->hasFocus())
            family->setEditText(font.family());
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
    void preset(Obj settings) {
        if (edit->isReadOnly())
            return;
        auto cursor = edit->textCursor();
        if (!cursor.hasSelection())
            cursor.select(QTextCursor::BlockUnderCursor);
        auto fmt = character(settings);
        if (edit->textCursor().hasSelection() || !cursor.hasSelection())
            edit->mergeCurrentCharFormat(fmt);
        else
            cursor.mergeCharFormat(fmt);
        paper->focusEditor();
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
    void equation(QTextCursor cursor) {
        if (edit->isReadOnly())
            return;
        if (cursor.currentTable() || cursor.hasComplexSelection())
            throw QString("Уравнения доступны в основном тексте вне таблицы.");
        QString source = cursor.selectedText();
        if (source == QString(QChar::ObjectReplacementCharacter) &&
            equations::isEquation(cursor.charFormat()))
            source = cursor.charFormat().stringProperty(equations::Source);
        auto expr = equations::edit(this, worker, source);
        if (!expr.isEmpty()) {
            cursor.beginEditBlock();
            equations::insert(cursor, expr);
            cursor.endEditBlock();
            edit->setTextCursor(cursor);
            paper->reveal();
        }
        paper->focusEditor();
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
        auto paste = clipboardGroup(
            home, [this] { edit->paste(); }, [this] { edit->cut(); }, [this] { edit->copy(); });
        paste->addAction("С исходным оформлением     Ctrl+V", edit, &QTextEdit::paste);
        paste->addAction("Только текст     Ctrl+Shift+V", edit, &TextEditor::plainPaste);
        shortcut(QKeySequence("Ctrl+Shift+V"), [this] { edit->plainPaste(); });
        auto font = group(home, "Шрифт");
        auto line = row();
        font->addLayout(line);
        family = fontPicker(line, [this](QString name) {
            QTextCharFormat fmt;
            fmt.setFontFamily(name);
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
            if (!edit->isReadOnly()) {
                auto cursor = edit->textCursor();
                if (cursor.selectedText().contains(QChar::ObjectReplacementCharacter)) {
                    int from = cursor.selectionStart(), end = cursor.selectionEnd();
                    cursor.beginEditBlock();
                    while (from < end) {
                        if (cursor.document()->characterAt(from) == QChar::ObjectReplacementCharacter) {
                            ++from;
                            continue;
                        }
                        cursor.setPosition(from);
                        while (from < end &&
                               cursor.document()->characterAt(from) != QChar::ObjectReplacementCharacter)
                            ++from;
                        cursor.setPosition(from, QTextCursor::KeepAnchor);
                        cursor.setCharFormat({});
                    }
                    cursor.endEditBlock();
                } else
                    edit->setCurrentCharFormat({});
            }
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
        Presets items{
            {"Обычный",
             {{"points", 12}, {"bold", false}, {"color", "192836"}, {"family", "Liberation Sans"}}},
            {"Заголовок 1", {{"points", 22}, {"bold", true}, {"color", "2054AD"}}},
            {"Заголовок 2", {{"points", 16}, {"bold", true}, {"color", "244470"}}},
            {"Заголовок 3", {{"points", 13}, {"bold", true}, {"color", "385777"}}},
            {"Подзаголовок", {{"points", 14}, {"italic", true}, {"color", "506788"}}},
            {"Цитата",
             {{"points", 13}, {"family", "Liberation Serif"}, {"color", "354F66"}, {"italic", true}}},
            {"Код", {{"points", 11}, {"family", "Liberation Mono"}, {"color", "11614E"}}},
            {"Подпись", {{"points", 10}, {"italic", true}, {"color", "5F6974"}}},
            {"Акцент", {{"points", 12}, {"bold", true}, {"color", "954126"}}}};
        for (int i = 0; i < 4; ++i) {
            auto item = items[i];
            shortcut(QKeySequence("Ctrl+Alt+" + QString::number(i)), [this, item] { preset(item.second); });
            if (i >= 2)
                continue;
            auto btn = button(r, "type", item.first, [this, item] { preset(item.second); });
            btn->setToolButtonStyle(Qt::ToolButtonTextOnly);
            btn->setFixedSize(i ? 126 : 96, 47);
            btn->setStyleSheet(
                QString("QToolButton { font-size:%1px; color:#%2; border-color:#dbe2eb; font-weight:%3; }")
                    .arg(i ? 16 : 14)
                    .arg(item.second["color"].toString())
                    .arg(i ? "bold" : "normal"));
        }
        styleMenu(
            r, items, [this] { return ::fontInfo(edit->currentCharFormat()); },
            [this](Obj value) { preset(value); });
        button(group(home, "Правка"), "search", "Найти", [this] { showFind(); }, true);
        button(group(home, "Экспорт"), "file-down", "PDF", [this] { exportPdf(); }, true);
        auto insert = tab("Вставка");
        edit->editEquation = [this](QTextCursor cursor) { attempt([&] { equation(cursor); }); };
        auto newEquation = [this] { equation(edit->textCursor()); };
        button(group(insert, "Математика"), "sigma", "Уравнение", newEquation, true);
        shortcut(QKeySequence("Alt+="), newEquation);
        button(group(insert, "Таблицы"), "table-2", "Таблица", [this] { table(); }, true);
        button(
            group(insert, "Текст"), "calendar-days", "Дата",
            [this] {
                if (!edit->isReadOnly())
                    edit->insertPlainText(QDate::currentDate().toString("dd.MM.yyyy"));
            },
            true);
        button(
            group(insert, "Страницы"), "file-plus-2", "Разрыв страницы", [this] { edit->pageBreak(true); },
            true);
        auto layout = tab("Разметка");
        button(
            group(layout, "Бумага и нумерация"), "ruler", "Параметры страницы", [this] { pageSettings(); },
            true);
        button(
            group(layout, "Страница"), "between-horizontal-start", "Разрыв (Ctrl+Enter)",
            [this] { edit->pageBreak(true); }, true);
        button(
            group(layout, "Текущий абзац"), "eraser", "Снять разрыв", [this] { edit->pageBreak(false); },
            true);
        button(
            group(layout, "Абзац"), "pilcrow", "Отступы и интервалы", [this] { paragraphSettings(); }, true);
        auto scripts = row();
        group(layout, "Текст")->addLayout(scripts);
        auto script = [&](QString label, QTextCharFormat::VerticalAlignment value) {
            button(
                scripts, "type", label,
                [this, value] {
                    QTextCharFormat fmt;
                    fmt.setVerticalAlignment(edit->currentCharFormat().verticalAlignment() == value
                                                 ? QTextCharFormat::AlignNormal
                                                 : value);
                    apply(fmt);
                },
                true);
        };
        script("Верхний индекс", QTextCharFormat::AlignSuperScript);
        script("Нижний индекс", QTextCharFormat::AlignSubScript);
        button(
            scripts, "paint-bucket", "Выделить цветом",
            [this] {
                QTextCharFormat fmt;
                fmt.setBackground(edit->currentCharFormat().background().color() == QColor(Qt::yellow)
                                      ? QBrush(Qt::NoBrush)
                                      : QBrush(Qt::yellow));
                apply(fmt);
            },
            true);
        auto view = tab("Вид");
        auto pages = row();
        group(view, "Отображение")->addLayout(pages);
        pageMode = button(
            pages, "file-text", "По страницам", [this] { togglePages(pageMode->isChecked()); }, true, true);
        pageMode->setChecked(edit->paginated);
        pageMode->setToolTip("Переключить постраничный и непрерывный вид");
        button(pages, "book-open", "Перейти к странице", [this] { gotoPage(); }, true);
        shortcut(QKeySequence("Ctrl+G"), [this] { gotoPage(); });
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
        statusBar()->insertWidget(0, pageLabel);
        connect(edit, &QTextEdit::cursorPositionChanged, this, [this] { updateCounter(); });
        connect(edit->document()->documentLayout(), &QAbstractTextDocumentLayout::pageCountChanged, this,
                [this] { updateCounter(); });
        connect(edit, &QTextEdit::currentCharFormatChanged, this, [this] { sync(); });
        connect(edit, &QTextEdit::cursorPositionChanged, this, [this] { sync(); });
        connect(edit->document(), &QTextDocument::modificationChanged, this, [this](bool on) { dirty(on); });
        connect(edit, &QTextEdit::undoAvailable, undoButton, &QToolButton::setEnabled);
        connect(edit, &QTextEdit::redoAvailable, redoButton, &QToolButton::setEnabled);
        undoButton->setEnabled(false);
        redoButton->setEnabled(false);
        countWords.setSingleShot(true);
        connect(edit, &QTextEdit::textChanged, this, [this] {
            countWords.start(240);
            if (documentPage(edit->document()) != activePage)
                updatePage();
        });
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
