#include "color_menu.h"
#include "office.h"
#include "document.h"
#include "paragraphlayout.h"
#include "equation.h"
#include "review.h"
#include "stories.h"
#include "ruler.h"
#include "verticalruler.h"
#include "editing.h"
#include "picturehandles.h"
#include "tableresize.h"

#include "clipboard.h"

class MathClipboard : public QMimeData {
public:
    QTextDocumentFragment fragment;
    bool textOnly = false;
    explicit MathClipboard(const QTextCursor &cursor) : fragment(cursor) {
        auto text = cursor.selectedText();
        for (int i = text.size() - 1; i >= 0; --i) {
            if (text[i] != QChar::ObjectReplacementCharacter)
                continue;
            auto at = cursor;
            at.setPosition(cursor.selectionStart() + i);
            auto found = equations::nearby(at);
            if (cursor.document()->characterAt(at.position()) == QChar::ObjectReplacementCharacter) {
                at.movePosition(QTextCursor::NextCharacter, QTextCursor::KeepAnchor);
                if (at.charFormat().isImageFormat()) {
                    // A picture URL is meaningful only in its original document.
                    textOnly = true;
                    text.remove(i, 1);
                    continue;
                }
            }
            if (!found.isNull())
                text.replace(i, 1, found.charFormat().stringProperty(equations::Source));
        }
        setText(text.replace(QChar::ParagraphSeparator, '\n'));
    }
};

class TextEditor : public QTextEdit {
    QMimeData *createMimeDataFromSelection() const override {
        auto cursor = textCursor();
        if (auto picture = pictures::copy(cursor))
            return picture;
        if (!cursor.hasComplexSelection() &&
            cursor.selectedText().contains(QChar::ObjectReplacementCharacter))
            return new MathClipboard(cursor);
        return QTextEdit::createMimeDataFromSelection();
    }
    std::optional<pictures::Drag> pictureDrag;
    std::optional<blueTable::Resize> tableDrag;
    QRect previousOutline;
    std::optional<pictures::Drag> pictureHit(QPoint point) const {
        if (painting || isReadOnly())
            return {};
        auto cursor = textCursor();
        auto frame = pictureRect(cursor);
        auto axis = pictures::handleAt(frame, point);
        if (!axis.isNull() || frame.contains(point))
            return pictures::Drag(cursor, point, axis, frame);
        cursor = pictureAt(cursorForPosition(point));
        frame = pictureRect(cursor);
        if (frame.contains(point))
            return pictures::Drag(cursor, point, {}, frame);
        return {};
    }
    void drawPictureFrame(QPainter &p) {
        if (painting || isReadOnly())
            return;
        auto frame = pictureRect(textCursor());
        if (!frame.isEmpty()) {
            // The handles show selection. Restore the actual image colours
            // over QTextEdit's semi-transparent selection highlight.
            p.save();
            p.setRenderHint(QPainter::SmoothPixmapTransform);
            p.drawImage(frame, pictures::fromSelection(textCursor()).pixels);
            p.restore();
        }
        if (pictureDrag)
            pictureDrag->paint(this, p);
        else
            pictures::outline(p, frame);
    }
    void mousePressEvent(QMouseEvent *event) override {
        if (event->button() == Qt::LeftButton) {
            auto hit = pictureHit(event->pos());
            if (hit && (!hit->axis.isNull() || !event->modifiers().testFlag(Qt::ShiftModifier))) {
                if (hit->cursor != textCursor())
                    setTextCursor(hit->cursor);
                pictureDrag = *hit;
                viewport()->setCursor(hit->axis.isNull() ? Qt::ClosedHandCursor : pictures::pointer(hit->axis));
                viewport()->update();
                event->accept();
                return;
            }
        }
        if (!painting && event->button() == Qt::LeftButton && event->modifiers() == Qt::NoModifier) {
            tableDrag = blueTable::nearEdge(this, event->pos());
            if (tableDrag) {
                tableDrag->begin();
                viewport()->setCursor(tableDrag->column ? Qt::SplitHCursor : Qt::SplitVCursor);
                viewport()->update();
                event->accept();
                return;
            }
        }
        if (painting && event->button() == Qt::LeftButton &&
            !event->modifiers().testFlag(Qt::ShiftModifier)) {
            // Avoid beginning a drag of the source text.
            auto c = textCursor();
            c.clearSelection();
            setTextCursor(c);
        }
        QTextEdit::mousePressEvent(event);
    }
    void mouseMoveEvent(QMouseEvent *event) override {
        if (pictureDrag) {
            pictureDrag->track(this, event, pictureArea());
            event->accept();
            return;
        }
        if (tableDrag) {
            tableDrag->move(event->pos());
            viewport()->update();
            event->accept();
            return;
        }
        if (!event->buttons() && !painting) {
            if (auto hit = pictureHit(event->pos())) {
                viewport()->setCursor(pictures::pointer(hit->axis));
                return;
            }
            if (auto hit = blueTable::nearEdge(this, event->pos())) {
                viewport()->setCursor(hit->column ? Qt::SplitHCursor : Qt::SplitVCursor);
                return;
            }
        }
        auto shape = viewport()->cursor().shape();
        if (shape == Qt::SizeFDiagCursor || shape == Qt::SizeBDiagCursor || shape == Qt::SizeAllCursor ||
            shape == Qt::SizeHorCursor || shape == Qt::SizeVerCursor ||
            shape == Qt::SplitHCursor || shape == Qt::SplitVCursor)
            viewport()->setCursor(Qt::IBeamCursor);
        QTextEdit::mouseMoveEvent(event);
    }
    void focusOutEvent(QFocusEvent *event) override {
        cancelPictureDrag();
        cancelTableDrag();
        QTextEdit::focusOutEvent(event);
    }
    void mouseReleaseEvent(QMouseEvent *event) override {
        if (tableDrag && event->button() == Qt::LeftButton) {
            auto drag = *tableDrag;
            drag.move(event->pos());
            cancelTableDrag();
            if (!isReadOnly())
                drag.commit();
            event->accept();
            return;
        }
        if (pictureDrag && event->button() == Qt::LeftButton) {
            pictureDrag->track(this, event, pictureArea());
            auto drag = *pictureDrag;
            cancelPictureDrag();
            drag.finish(this, duplicatePicture);
            event->accept();
            return;
        }
        QTextEdit::mouseReleaseEvent(event);
        if (painting && event->button() == Qt::LeftButton && applyPaint) {
            applyPaint();
        } else if (event->button() == Qt::LeftButton && !textCursor().hasSelection()) {
            auto picture = pictureAt(cursorForPosition(event->pos()));
            if (pictureRect(picture).contains(event->pos()))
                setTextCursor(picture);
        }
    }
    void mouseDoubleClickEvent(QMouseEvent *event) override {
        auto picture = pictureAt(cursorForPosition(event->pos()));
        if (resizePicture && !isReadOnly() && !picture.isNull()) {
            resizePicture(picture);
            return;
        }
        auto found = equations::nearby(cursorForPosition(event->pos()));
        if (!isReadOnly() && !found.isNull() && editEquation) {
            editEquation(found);
            return;
        }
        QTextEdit::mouseDoubleClickEvent(event);
    }

    bool canInsertFromMimeData(const QMimeData *data) const override {
        return !isReadOnly() && data && (pictures::available(data) || QTextEdit::canInsertFromMimeData(data));
    }
    void insertFromMimeData(const QMimeData *data) override {
        if (isReadOnly() || !data)
            return;
        if (auto local = dynamic_cast<const MathClipboard *>(data)) {
            if (local->textOnly || textCursor().currentTable()) {
                if (!local->text().isEmpty())
                    insertPlainText(local->text());
            } else
                textCursor().insertFragment(local->fragment);
            return;
        }
        // A spreadsheet or browser selection can expose both rich text
        // and a bitmap. Preserve real rich text, but an HTML img plus an
        // alternate URL must not mask a screenshot on the clipboard.
        ClipboardDocument source;
        const bool richText = data->hasHtml() && source.load(data->html());
        if (pastePicture && pictures::available(data) &&
            (!richText || source.toPlainText().remove(QChar::ObjectReplacementCharacter).trimmed().isEmpty())) {
            pastePicture(data);
            return;
        }
        if (!richText) {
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
        if (event->key() == Qt::Key_Tab && event->modifiers() == Qt::NoModifier &&
            !isReadOnly() && !textCursor().hasSelection()) {
            auto cursor = textCursor();
            if (auto table = cursor.currentTable()) {
                auto cell = table->cellAt(cursor);
                if (cell.isValid() && cell.row() == table->rows() - 1 && cell.column() == table->columns() - 1) {
                    if ((table->rows() + 1) * table->columns() <= 100000) {
                        cursor.beginEditBlock();
                        blueTable::Properties saved(table->format());
                        table->appendRows(1);
                        blueTable::structure(table, saved, true, table->rows() - 1, false, false);
                        cursor.endEditBlock();
                        setTextCursor(table->cellAt(table->rows() - 1, 0).firstCursorPosition());
                    }
                    return;
                }
            }
        }
        if (event->modifiers() == Qt::ControlModifier && event->key() == Qt::Key_K && editLink) {
            editLink();
            return;
        }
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
        if (!isReadOnly() && event->matches(QKeySequence::InsertParagraphSeparator) &&
            !textCursor().currentTable() && !textCursor().currentList() && !textCursor().hasSelection() &&
            textCursor().atBlockEnd() && paragraph::level(textCursor().blockFormat().stringProperty(paragraph::Style))) {
            // Like Word's built-in headings, continue in the body style.
            auto c = textCursor();
            QTextBlockFormat normal;
            normal.setProperty(paragraph::Style, "Normal");
            c.insertBlock(normal, QTextCharFormat());
            setTextCursor(c);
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
        if (guideY >= 0) {
            p.setPen(QPen(QColor("#2054ad"), 1, Qt::DashLine));
            p.drawLine(0, qRound(guideY), viewport()->width(), qRound(guideY));
        }
        drawPictureFrame(p);
        if (tableDrag)
            tableDrag->draw(p);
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
                auto frame = document()->rootFrame()->frameFormat();
                int left = qRound(frame.leftMargin());
                int width = qMax(0, viewport()->width() - left - qRound(frame.rightMargin()));
                p.setPen(QColor("#63748b"));
                if (frame.topMargin() > 38)
                    p.drawText(left, y - pageHeight + 16, width, 20, Qt::AlignLeft,
                               p.fontMetrics().elidedText(setup["header"].toString(), Qt::ElideRight, width));
                if (frame.bottomMargin() > 38) {
                    if (setup["page_numbers"].toBool()) {
                        auto label = QString("Стр. %1 / %2").arg(page).arg(count);
                        p.drawText(left, y - 37, width, 20, Qt::AlignRight, label);
                        width = qMax(0, width - p.fontMetrics().horizontalAdvance(label) - 12);
                    }
                    p.drawText(left, y - 37, width, 20, Qt::AlignLeft,
                               p.fontMetrics().elidedText(setup["footer"].toString(), Qt::ElideRight, width));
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
    TextEditor() {
        viewport()->setMouseTracking(true);
        // A grip extends beyond the selected character's normal repaint area.
        auto outline = [this] {
            auto current = pictureRect(textCursor());
            if (!previousOutline.isEmpty())
                viewport()->update(previousOutline.adjusted(-9, -9, 9, 9));
            if (!current.isEmpty())
                viewport()->update(current.adjusted(-9, -9, 9, 9));
            previousOutline = current;
        };
        connect(this, &QTextEdit::selectionChanged, this, outline);
        connect(this, &QTextEdit::textChanged, this, outline);
    }
    bool cancelTableDrag() {
        if (!tableDrag)
            return false;
        tableDrag.reset();
        viewport()->setCursor(Qt::IBeamCursor);
        viewport()->update();
        return true;
    }
    bool cancelPictureDrag() {
        if (!pictureDrag)
            return false;
        pictureDrag.reset();
        viewport()->setCursor(Qt::IBeamCursor);
        viewport()->update();
        return true;
    }
    QRect pictureRect(QTextCursor cursor) const {
        if (cursor.isNull() || cursor.selectionEnd() - cursor.selectionStart() != 1 ||
            !cursor.charFormat().isImageFormat())
            return {};
        auto image = cursor.charFormat().toImageFormat();
        QSize size(qRound(image.width()), qRound(image.height()));
        if (size.isEmpty())
            return {};
        cursor.setPosition(cursor.selectionStart());
        auto caret = cursorRect(cursor);
        auto block = cursor.block();
        auto line = block.layout()->lineForTextPosition(cursor.position() - block.position());
        if (!line.isValid())
            return {};
        int x = caret.left();
        if (block.textDirection() == Qt::RightToLeft)
            x -= size.width();
        // Inline pictures occupy the space above the text baseline.
        return QRect(QPoint(x, caret.top() + qRound(line.ascent()) - size.height()), size);
    }
    std::function<void(QTextCursor)> editEquation;
    std::function<void()> editLink;
    std::function<void(const QMimeData *)> pastePicture;
    std::function<void(QTextCursor)> resizePicture;
    std::function<void(QTextCursor, pictures::Source)> duplicatePicture;
    std::function<void(QMenu *, QTextCursor)> pictureActions;
    std::function<void(QTextCursor)> styleTable;
    std::function<void(QTextCursor, int)> tableOptions;
    bool painting = false;
    std::function<void()> applyPaint;
    bool paginated = QSettings().value("view/pages", true).toBool();
    int pageHeight = 1123;
    double guideY = -1;
    void layoutPages() {
        QSizeF size(qMax(1, viewport()->width()), paginated ? pageHeight : -1);
        if (document()->pageSize() != size)
            document()->setPageSize(size);
        viewport()->update();
    }
    int currentPage() const {
        return 1 + qMax(0, cursorRect().center().y() + verticalScrollBar()->value()) / pageHeight;
    }
    QSize pictureArea() const {
        auto frame = document()->rootFrame()->frameFormat();
        int w = viewport()->width() - qCeil(frame.leftMargin() + frame.rightMargin()) - 4;
        int h = pageHeight - qCeil(frame.topMargin() + frame.bottomMargin()) - 12;
        return {qBound(1, w, 3200), qBound(1, h, 3200)};
    }
    static QTextCursor pictureAt(QTextCursor cursor) {
        auto doc = cursor.document();
        int at = cursor.position();
        if (cursor.hasSelection()) {
            if (cursor.selectionEnd() - cursor.selectionStart() != 1 || !cursor.charFormat().isImageFormat())
                return {};
            at = cursor.selectionStart();
        }
        for (int pos : {at, at - 1}) {
            if (pos < 0 || pos >= doc->characterCount() - 1 ||
                doc->characterAt(pos) != QChar::ObjectReplacementCharacter)
                continue;
            cursor.setPosition(pos);
            cursor.setPosition(pos + 1, QTextCursor::KeepAnchor);
            if (cursor.charFormat().isImageFormat())
                return cursor;
        }
        return {};
    }
    void tableActions(QMenu *menu, QTextCursor cursor) {
        auto table = cursor.currentTable();
        if (!table || isReadOnly())
            return;
        auto at = table->cellAt(cursor);
        if (!at.isValid())
            return;
        menu->addSeparator();
        blueTable::menu(this, menu, cursor, tableOptions);
        if (styleTable)
            menu->addAction(glyph("palette"), "Оформление таблицы…", this,
                            [this, cursor] { styleTable(cursor); });
        auto add = [&](QString label, bool row, int offset, bool remove, bool duplicate = false) {
            int length = row ? table->rows() : table->columns();
            bool allowed = remove ? length > 1
                                  : ((row || length < 63) &&
                                     (length + 1) * (row ? table->columns() : table->rows()) <= 100000);
            auto task = [this, cursor, row, offset, remove, duplicate]() mutable {
                auto grid = cursor.currentTable();
                if (isReadOnly() || !grid)
                    return;
                auto cell = grid->cellAt(cursor);
                if (!cell.isValid())
                    return;
                int r = cell.row(), c = cell.column();
                blueTable::Properties saved(grid->format());
                cursor.beginEditBlock();
                if (row) {
                    r += offset;
                    if (remove)
                        grid->removeRows(r, 1);
                    else
                        grid->insertRows(r, 1);
                } else {
                    c += offset;
                    if (remove)
                        grid->removeColumns(c, 1);
                    else
                        grid->insertColumns(c, 1);
                }
                if (duplicate) {
                    for (int j = 0; j < grid->columns(); ++j) {
                        auto from = grid->cellAt(r - 1, j);
                        auto range = from.firstCursorPosition();
                        range.setPosition(from.lastPosition(), QTextCursor::KeepAnchor);
                        auto target = grid->cellAt(r, j).firstCursorPosition();
                        target.setBlockFormat(from.firstCursorPosition().blockFormat());
                        if (range.hasSelection())
                            target.insertFragment(range.selection());
                    }
                }
                blueTable::structure(grid, saved, row, row ? r : c, remove, duplicate);
                cursor.endEditBlock();
                setTextCursor(grid->cellAt(qMin(r, grid->rows() - 1), qMin(c, grid->columns() - 1))
                                  .firstCursorPosition());
                setFocus();
            };
            menu->addAction(glyph(row ? "rows-3" : "columns-3"), label, this, task)->setEnabled(allowed);
        };
        add("Вставить строку выше", true, 0, false);
        add("Вставить строку ниже", true, 1, false);
        add("Дублировать строку", true, 1, false, true);
        add("Вставить столбец слева", false, 0, false);
        add("Вставить столбец справа", false, 1, false);
        add("Удалить строку", true, 0, true);
        add("Удалить столбец", false, 0, true);
        menu->addAction("Удалить таблицу", this, [this, cursor]() mutable {
            if (isReadOnly() || !cursor.currentTable())
                return;
            auto table = cursor.currentTable();
            cursor.beginEditBlock();
            table->removeRows(0, table->rows());
            cursor.endEditBlock();
            setTextCursor(cursor);
            setFocus();
        });
    }
    QMenu *buildMenu(QPoint pos) {
        auto menu = createStandardContextMenu(pos);
        auto target = cursorForPosition(pos);
        auto current = textCursor();
        if (target.currentTable() && target.currentTable() == current.currentTable()) {
            auto cell = target.currentTable()->cellAt(target);
            if (cell.isValid() && blueTable::selection(current).contains(cell.column(), cell.row()))
                target = current;
        }
        tableActions(menu, target);
        auto picture = pictureAt(cursorForPosition(pos));
        if (!picture.isNull() && pictureActions)
            pictureActions(menu, picture);
        auto found = equations::nearby(cursorForPosition(pos));
        if (!isReadOnly() && !found.isNull() && editEquation)
            menu->addAction("Изменить уравнение…", this, [this, found] { editEquation(found); });
        if (!isReadOnly()) {
            menu->addSeparator();
            menu->addAction(glyph("clipboard-paste"), "Вставить с оформлением     Ctrl+V", this,
                            &QTextEdit::paste)
                ->setEnabled(canPaste());
            if (pastePicture && pictures::available(QApplication::clipboard()->mimeData()))
                menu->addAction(glyph("blue-picture"), "Вставить как рисунок", this,
                                [this] { pastePicture(QApplication::clipboard()->mimeData()); });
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
    ParagraphRuler *ruler = new ParagraphRuler(paper, edit);
    VerticalRuler *vertical = new VerticalRuler(paper, edit);
    QToolButton *verticalButton = nullptr;
    QWidget *rulerCorner = new QWidget;
    void updateRulers() {
        bool enabled = edit->paginated && !ruler->isHidden() && verticalButton->isChecked();
        vertical->setVisible(enabled);
        rulerCorner->setVisible(enabled);
        verticalButton->setEnabled(edit->paginated && !ruler->isHidden());
    }
    QLineEdit *outlineSearch = new QLineEdit;
    Obj activePage;
    QComboBox *family = nullptr;
    QComboBox *size = new QComboBox;
    QToolButton *bold, *italic, *underline, *strike;
    QToolButton *paintButton = nullptr;
    bool pinned = false;
    std::optional<editing::Sample> sample;
    QMap<Qt::AlignmentFlag, QToolButton *> alignButtons;
    QTimer countWords;
    QToolButton *pageMode = nullptr;
    QLabel *pageLabel = new QLabel;
    QWidget *outlinePanel = new QWidget;
    QTreeWidget *outline = new QTreeWidget;
    QLabel *outlineHelp = new QLabel;
    QToolButton *outlineButton = nullptr;
    QToolButton *marksButton = nullptr;
    QToolButton *commentsButton = nullptr;
    QWidget *commentsPanel = new QWidget;
    QTextEdit *commentText = new QTextEdit;
    Array unanchoredComments;
    Obj metadata;
    QByteArray hash;
    bool imported = false;
    qint64 picturePixels = 0;
    std::optional<WordSnapshot> source;
    QWidget *findBar = new QWidget;
    QWidget *replaceRow = new QWidget;
    QPushButton *toggleReplace = new QPushButton("Замена");
    QLabel *matchCount = new QLabel;
    QTimer searchTimer;
    QVector<int> matchOffsets;
    QList<QTextEdit::ExtraSelection> commentMarks, matchMarks;
    QLineEdit *needle = new QLineEdit;
    QLineEdit *replacement = new QLineEdit;
    QCheckBox *matchCase = new QCheckBox("Учитывать регистр");
    QCheckBox *wholeWords = new QCheckBox("Слово целиком");
    QLabel *warning = new QLabel;
    void history(bool redo) override {
        if (redo)
            edit->redo();
        else
            edit->undo();
        showComments();
    }
    void fitPage(bool whole) {
        if (whole && !edit->paginated)
            togglePages(true);
        const int page = edit->currentPage();
        const auto room = paper->viewport()->size() - QSize(36, 36);
        int zoom = 100 * room.width() / edit->width();
        if (whole)
            zoom = qMin(zoom, 100 * room.height() / edit->pageHeight);
        const auto center = paper->mapToScene(paper->viewport()->rect().center());
        setZoom(zoom);
        paper->centerOn(edit->width() * .5, whole ? (page - .5) * edit->pageHeight : center.y());
        paper->focusEditor();
    }
    void scale(int v) override {
        paper->setTransform(QTransform::fromScale(v / 100., v / 100.));
        vertical->update();
        ruler->update();
        paper->reveal();
    }
    bool needsCopy() const override {
        return modified && (imported || (source && !source->changes(WordSnapshot(edit->document()))));
    }
    void loadDocument(const QString &name, bool asTemplate) override {
        WordData data;
        worker.run([&](Engine &current) {
            Engine next;
            data = readWord(next, name, asTemplate);
            current = std::move(next);
        });
        edit->cancelPictureDrag();
        edit->cancelTableDrag();
        stopPainter();
        sample.reset();
        findBar->hide();
        searchTimer.stop();
        matchMarks.clear();
        matchOffsets.clear();
        hash = data.hash;
        metadata = data.info;
        picturePixels = 0;
        for (const auto &image : data.images)
            picturePixels += qint64(image.width()) * image.height();
        // A template instance is a new, untitled document. It still has
        // a source package for lossless edits, but no original to replace.
        imported = !name.isEmpty() && !asTemplate;
        edit->setReadOnly(metadata["read_only"].toBool());
        paintButton->setEnabled(!edit->isReadOnly());
        displayWord(edit->document(), data);
        source.reset();
        if (!name.isEmpty() && !edit->isReadOnly())
            source.emplace(edit->document());
        unanchoredComments = {};
        QSet<int> anchored;
        for (auto item : currentComments())
            anchored.insert(item.toObject()["id"].toInt(-1));
        for (auto item : metadata.value("comment_entries").toArray())
            if (!anchored.contains(item.toObject()["id"].toInt(-1)))
                unanchoredComments.append(item);
        edit->moveCursor(QTextCursor::Start);
        outlineSearch->clear();
        rebuildOutline();
        showComments();
        countWords.start(0);
        warning->setVisible(!name.isEmpty());
        warning->setText(edit->isReadOnly() ? "Документ защищён от изменений."
                         : asTemplate ? "Документ создан по шаблону. В редакторе видны не все объекты."
                                            : "Часть объектов может отображаться иначе. Изменения сохраняются в копию.");
        updatePage();
        paper->verticalScrollBar()->setValue(paper->verticalScrollBar()->minimum());
        paper->focusEditor();
        sync();
    }
    void rebuildOutline() {
        if (outlinePanel->isHidden())
            return;
        outline->clear();
        QVector<QTreeWidgetItem *> levels(10);
        for (auto it = edit->document()->rootFrame()->begin(); !it.atEnd(); ++it) {
            auto block = it.currentBlock();
            if (!block.isValid())
                continue;
            int level = paragraph::level(block.blockFormat().stringProperty(paragraph::Style));
            if (!level || block.text().trimmed().isEmpty())
                continue;
            int parent = level - 1;
            while (parent && !levels[parent])
                --parent;
            auto item = new QTreeWidgetItem(parent ? levels[parent] : outline->invisibleRootItem());
            const auto title = block.text().simplified();
            item->setText(0, title);
            item->setToolTip(0, title.toHtmlEscaped());
            item->setData(0, Qt::UserRole, block.position());
            if (level == 1) {
                auto font = item->font(0);
                font.setBold(true);
                item->setFont(0, font);
            }
            levels[level] = item;
            for (int deeper = level + 1; deeper < levels.size(); ++deeper)
                levels[deeper] = nullptr;
        }
        filterOutline();
    }
    void filterOutline() {
        const auto text = outlineSearch->text().trimmed();
        // Keep ancestors visible for nested matches, but don't include
        // unrelated headings under them.
        std::function<bool(QTreeWidgetItem *)> visit = [&](QTreeWidgetItem *item) {
            bool visible = item->text(0).contains(text, Qt::CaseInsensitive);
            for (int i = 0; i < item->childCount(); ++i)
                visible |= visit(item->child(i));
            item->setHidden(!visible);
            return visible;
        };
        bool matches = false;
        for (int i = 0; i < outline->topLevelItemCount(); ++i)
            matches |= visit(outline->topLevelItem(i));
        outline->expandAll();
        outlineHelp->setText(text.isEmpty() ? "Примените стиль «Заголовок» на вкладке «Главная», "
                                             "чтобы перейти к разделу."
                                           : "Заголовки не найдены.");
        outlineHelp->setVisible(!matches);
    }
    Array currentComments() const {
        Array entries;
        for (auto block = edit->document()->begin(); block.isValid(); block = block.next()) {
            QMap<int, Obj> ordered;
            for (auto note : wordComments(block)) {
                int start = block.position() + note.value("start").toInt();
                note["start"] = start;
                note["end"] = block.position() + note.value("end").toInt();
                ordered.insert(start, note);
            }
            for (const auto &note : ordered)
                entries.append(note);
        }
        for (auto item : unanchoredComments)
            entries.append(item);
        return entries;
    }
    void nextComment() {
        Obj first, next;
        for (auto item : currentComments()) {
            auto note = item.toObject();
            if (!note.contains("start"))
                continue;
            if (first.isEmpty())
                first = note;
            if (note["start"].toInt() > edit->textCursor().selectionStart()) {
                next = note;
                break;
            }
        }
        if (next.isEmpty())
            next = first;
        if (next.isEmpty()) {
            message("Нет примечаний с доступным фрагментом текста.");
            return;
        }
        QTextCursor cursor(edit->document());
        cursor.setPosition(next["start"].toInt());
        cursor.setPosition(next["end"].toInt(), QTextCursor::KeepAnchor);
        edit->setTextCursor(cursor);
        commentsButton->setChecked(true);
        showComments();
        paper->focusEditor();
        paper->reveal();
    }
    void comment(bool remove = false, bool existing = false) {
        if (edit->isReadOnly())
            return;
        auto cursor = edit->textCursor();
        const auto block = cursor.block();
        const int start = cursor.selectionStart() - block.position();
        const int end = cursor.selectionEnd() - block.position();
        if (cursor.currentTable() || cursor.hasComplexSelection() || start < 0 ||
            end >= block.length() || block.text().contains(QChar::ObjectReplacementCharacter) ||
            block.text().contains(QChar::LineSeparator)) {
            message("Выберите фрагмент одного абзаца без рисунков, уравнений и таблиц.");
            return;
        }
        Obj current;
        auto overlaps = [&](int a, int b) {
            return start < b && (start == end ? start >= a : end > a);
        };
        for (const auto &link : wordLinks(block))
            if (overlaps(link.start, link.end)) {
                message("Выберите фрагмент без гиперссылок.");
                return;
            }
        for (auto note : wordComments(block)) {
            int a = note.value("start").toInt(), b = note.value("end").toInt();
            if (!overlaps(a, b))
                continue;
            if (start < a || end > b || note.value("disjoint").toBool()) {
                message("Выберите фрагмент внутри одного примечания.");
                return;
            }
            current = note;
            current.remove("start");
            current.remove("end");
            cursor.setPosition(block.position() + a);
            cursor.setPosition(block.position() + b, QTextCursor::KeepAnchor);
            break;
        }
        if ((remove || existing) && current.isEmpty()) {
            message("Установите курсор внутри примечания или выберите «Следующее».");
            return;
        }
        if (cursor.selectedText().trimmed().isEmpty()) {
            message("Выделите текст, к которому хотите добавить примечание.");
            return;
        }
        Obj note;
        if (!remove) {
            const bool adding = current.isEmpty();
            QDialog dialog(this);
            dialog.setObjectName("commentEditor");
            dialog.setWindowTitle(adding ? "Новое примечание" : "Изменить примечание");
            auto form = new QFormLayout(&dialog);
            auto anchor = new QLabel;
            anchor->setTextFormat(Qt::PlainText);
            anchor->setText(anchor->fontMetrics().elidedText(cursor.selectedText(), Qt::ElideRight, 360));
            form->addRow("Фрагмент", anchor);
            auto author = new QLineEdit(adding ? QSettings().value("comments/author", "Rusty Office").toString()
                                              : current["author"].toString());
            author->setObjectName("author");
            author->setReadOnly(!adding);
            form->addRow("Автор", author);
            auto body = new QLineEdit(current.value("text").toString());
            body->setObjectName("commentBody");
            body->setMinimumWidth(360);
            form->addRow("Примечание", body);
            auto buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
            auto ok = buttons->button(QDialogButtonBox::Ok);
            ok->setText(adding ? "Добавить" : "Применить");
            auto validate = [=] {
                auto name = author->text().trimmed().toUtf8();
                auto text = body->text().trimmed().toUtf8();
                ok->setEnabled(!text.isEmpty() && text.size() <= 32767 && !text.contains('\t') &&
                               (!adding || (!name.isEmpty() && name.size() <= 255 && !name.contains('\t'))));
            };
            connect(body, &QLineEdit::textChanged, &dialog, validate);
            connect(author, &QLineEdit::textChanged, &dialog, validate);
            connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
            connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
            form->addRow(buttons);
            validate();
            body->setFocus();
            if (dialog.exec() != QDialog::Accepted || !ok->isEnabled())
                return;
            note = current;
            if (adding) {
                QSet<int> ids;
                for (auto item : currentComments())
                    ids.insert(item.toObject()["id"].toInt(-1));
                for (auto item : metadata.value("comment_entries").toArray())
                    ids.insert(item.toObject()["id"].toInt(-1));
                int id = 0;
                while (ids.contains(id))
                    ++id;
                note["id"] = id;
                note["author"] = author->text().trimmed();
                QSettings().setValue("comments/author", author->text().trimmed());
            }
            note["text"] = body->text().trimmed();
            if (note == current)
                return;
        }
        QTextCharFormat annotation;
        annotation.setProperty(paragraph::Comment, note);
        cursor.mergeCharFormat(annotation);
        edit->setTextCursor(cursor);
        commentsButton->setChecked(true);
        showComments();
        paper->focusEditor();
    }
    void showComments() {
        commentsPanel->setVisible(commentsButton->isChecked());
        if (!commentsButton->isChecked()) {
            commentMarks.clear();
            edit->setExtraSelections(matchMarks);
            return;
        }
        commentText->clear();
        QTextCursor cursor(commentText->document());
        QTextCharFormat author, text;
        author.setFontWeight(QFont::Bold);
        author.setForeground(QColor("#2054ad"));
        text.setForeground(QColor("#233348"));
        auto entries = currentComments();
        QList<QTextEdit::ExtraSelection> marks;
        int selected = 0;
        if (entries.isEmpty())
            cursor.insertText("Нет примечаний. Выделите текст и нажмите Ctrl+Alt+M.", text);
        for (auto entry : entries) {
            const auto item = entry.toObject();
            auto name = item["author"].toString();
            if (name.isEmpty())
                name = "Без подписи";
            if (item.contains("start")) {
                QTextEdit::ExtraSelection mark;
                mark.cursor = QTextCursor(edit->document());
                mark.cursor.setPosition(item["start"].toInt());
                mark.cursor.setPosition(item["end"].toInt(), QTextCursor::KeepAnchor);
                mark.format.setBackground(QColor("#ffedb5"));
                marks.append(mark);
                if (mark.cursor.selectionStart() == edit->textCursor().selectionStart())
                    selected = cursor.position();
                cursor.insertText("«" + mark.cursor.selectedText().left(64) + "»\n", text);
            }
            cursor.insertText(name + "\n", author);
            if (!item["date"].toString().isEmpty())
                cursor.insertText(item["date"].toString() + "\n", text);
            cursor.insertText(item["text"].toString() + "\n\n", text);
        }
        commentMarks = marks;
        edit->setExtraSelections(commentMarks + matchMarks);
        cursor.setPosition(selected);
        commentText->setTextCursor(cursor);
        commentText->ensureCursorVisible();
    }
    void setupComments(QHBoxLayout *workspace) {
        workspace->addWidget(commentsPanel);
        commentsPanel->setFixedWidth(266);
        auto col = column(commentsPanel);
        col->setContentsMargins(10, 12, 12, 8);
        auto title = new QLabel("Примечания");
        title->setStyleSheet("font-weight:bold; font-size:17px; color:#2054ad;");
        auto top = row();
        col->addLayout(top);
        top->addWidget(title, 1);
        button(top, "x", "Закрыть примечания", [this] { commentsButton->click(); });
        commentText->setReadOnly(true);
        commentText->setAcceptRichText(false);
        commentText->setStyleSheet("background:transparent; border:0;");
        col->addWidget(commentText, 1);
        commentsPanel->hide();
    }
    struct Stats {
        int words = 0, letters = 0, withSpaces = 0;
    };
    Stats totalStats;
    QTimer selectionTimer;
    void updateStatistics() {
        auto cursor = edit->textCursor();
        if (cursor.hasSelection()) {
            auto counts = statistics(cursor.selectedText());
            detail->setText(QString("Слов   %1 из %2      •      Знаков   %3")
                                .arg(counts.words).arg(totalStats.words).arg(counts.withSpaces));
        } else {
            detail->setText(QString("Слов   %1      •      Знаков   %2")
                                .arg(totalStats.words).arg(totalStats.withSpaces));
        }
    }
    static Stats statistics(const QString &text) {
        Stats result;
        bool inWord = false;
        for (int i = 0; i < text.size(); ++i) {
            auto c = text.at(i);
            bool line = c == '\n' || c == '\r' || c == QChar::ParagraphSeparator ||
                        c == QChar::LineSeparator || c.unicode() == 0xfdd0 || c.unicode() == 0xfdd1;
            bool letter = !line && !c.isSpace() && c != QChar::ObjectReplacementCharacter;
            if (letter && !inWord)
                ++result.words;
            inWord = letter;
            if (!line && c != QChar::ObjectReplacementCharacter) {
                ++result.withSpaces;
                if (letter)
                    ++result.letters;
            }
            if (c.isHighSurrogate() && i + 1 < text.size() && text.at(i + 1).isLowSurrogate())
                ++i;
        }
        return result;
    }
    void showStatistics() {
        auto cursor = edit->textCursor();
        bool selected = cursor.hasSelection();
        auto counts = statistics(selected ? cursor.selectedText() : edit->toPlainText());
        QDialog dlg(this);
        dlg.setWindowTitle(selected ? "Статистика выделения" : "Статистика документа");
        auto form = new QFormLayout(&dlg);
        auto add = [&](QString title, int value) {
            auto field = new QLabel(QLocale().toString(value));
            field->setAlignment(Qt::AlignRight);
            form->addRow(title, field);
        };
        if (!selected && edit->paginated)
            add("Страниц в редакторе", edit->document()->pageCount());
        add("Слов", counts.words);
        add("Знаков без пробелов", counts.letters);
        add("Знаков с пробелами", counts.withSpaces);
        if (!selected)
            add("Абзацев, включая таблицы", edit->document()->blockCount());
        auto buttons = new QDialogButtonBox(QDialogButtonBox::Close);
        form->addRow(buttons);
        connect(buttons, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
        dlg.exec();
    }
    bool propose(ReviewSession &session) {
        auto cursor = edit->textCursor();
        auto change = reviewRange(cursor, source.has_value());
        const auto selected = cursor.selectedText();
        if (selected.size() > 32767)
            throw QString("Выберите фрагмент короче 32 768 знаков.");
        QDialog dialog(this);
        dialog.setObjectName("proposal");
        dialog.setWindowTitle("Предложить исправление");
        auto layout = new QFormLayout(&dialog);
        auto author = new QLineEdit(QSettings().value("comments/author", "Rusty Office").toString());
        author->setObjectName("author");
        layout->addRow("Автор", author);
        auto original = new QLineEdit(selected);
        original->setReadOnly(true);
        original->setPlaceholderText("Вставка в позиции курсора");
        original->setMinimumWidth(380);
        layout->addRow("Фрагмент", original);
        auto text = new QLineEdit(selected);
        text->setObjectName("proposedText");
        text->setPlaceholderText(selected.isEmpty() ? "Введите текст" : "Удалить фрагмент");
        layout->addRow("Новый текст", text);
        auto buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
        auto record = buttons->button(QDialogButtonBox::Ok);
        auto validate = [=] {
            record->setText(text->text().isEmpty() && !selected.isEmpty() ? "Предложить удаление"
                                                                           : "Записать");
            auto name = author->text().trimmed();
            record->setEnabled(!name.isEmpty() && name.toUtf8().size() <= 255 && selected != text->text());
        };
        connect(text, &QLineEdit::textChanged, &dialog, validate);
        connect(author, &QLineEdit::textChanged, &dialog, validate);
        connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
        connect(buttons, &QDialogButtonBox::accepted, &dialog, [&] {
            if (!record->isEnabled())
                return;
            change["text"] = text->text();
            change["author"] = author->text().trimmed();
            if (attempt([&] { session.apply({{"op", "track_change"}, {"change", change}}); })) {
                QSettings().setValue("comments/author", author->text().trimmed());
                dialog.accept();
            }
        });
        layout->addRow(buttons);
        validate();
        text->selectAll();
        text->setFocus();
        return dialog.exec() == QDialog::Accepted;
    }
    void reviewDocument(bool add = false) {
        const auto editable = !edit->isReadOnly();
        if (add && !editable)
            throw QString("Документ защищён от изменений.");
        // This path, shared with template export, refuses lossy conversion
        // when unsaved edits cannot be patched onto the original package.
        std::optional<ReviewSession> session;
        templateSnapshot([&](Engine &doc) { session.emplace(worker, doc); });
        if (add && !propose(*session))
            return;
        showReview(*session);
    }
    void recordEdits() {
        if (edit->isReadOnly())
            throw QString("Документ защищён от изменений.");
        if (!source || !modified)
            throw QString("Откройте сохранённый документ, измените текст и выберите «Записать правки» "
                          "до сохранения изменений.");
        auto changes = typedChanges(*source, WordSnapshot(edit->document()));
        bool ok = false;
        auto author = QInputDialog::getText(
            this, "Записать правки",
            QString("Изменено абзацев — %1. В каждом будет записана одна замена, вставка или удаление.\n"
                    "Укажите автора исправлений.").arg(changes.size()), QLineEdit::Normal,
            QSettings().value("comments/author", "Rusty Office").toString(), &ok).trimmed();
        if (!ok)
            return;
        if (author.isEmpty() || author.toUtf8().size() > 255)
            throw QString("Укажите имя автора длиной до 255 байт.");
        std::optional<ReviewSession> session;
        worker.run([&](Engine &current) { session.emplace(worker, current); });
        // Only publish the group to the review timeline if every changed
        // paragraph passed both Qt's and the original XML's checks.
        session->applySeries(trackedRequests(changes, author));
        QSettings().setValue("comments/author", author);
        showReview(*session);
    }
    void showReview(ReviewSession &session) {
        ReviewDialog dialog(this, session, !edit->isReadOnly(), [&] {
            attempt([&] {
                auto base = path.isEmpty() ? QString("Документ") : QFileInfo(path).completeBaseName();
                auto name = destination(metadata["format"].toString("docx"), base + " — исправления");
                if (!name.isEmpty()) {
                    session.saveCopy(name, path);
                    dialog.accept();
                    message("Сохранена копия с исправлениями — " + name);
                }
            });
        });
        dialog.exec();
        paper->focusEditor();
    }
    void setupOutline() {
        auto workspace = row(nullptr, 0);
        body->addLayout(workspace, 1);
        workspace->addWidget(outlinePanel);
        auto page = column(nullptr, 0);
        auto horizontal = row(nullptr, 0);
        rulerCorner->setFixedSize(vertical->width(), ruler->height());
        rulerCorner->setStyleSheet("background:#e9edf3");
        horizontal->addWidget(rulerCorner);
        horizontal->addWidget(ruler, 1);
        page->addLayout(horizontal);
        auto surface = row(nullptr, 0);
        surface->addWidget(vertical);
        surface->addWidget(paper, 1);
        page->addLayout(surface, 1);
        workspace->addLayout(page, 1);
        ruler->setVisible(QSettings().value("view/ruler", true).toBool());
        setupComments(workspace);
        outlinePanel->setFixedWidth(240);
        outlinePanel->setStyleSheet("QTreeWidget {background:transparent; border:0;} "
                                    "QTreeWidget::item {padding:5px 1px;} "
                                    "QTreeWidget::item:selected {background:#dce9fd; color:#164d95;}");
        auto col = column(outlinePanel);
        col->setContentsMargins(12, 12, 4, 8);
        auto top = row();
        col->addLayout(top);
        auto title = new QLabel("Заголовки");
        title->setStyleSheet("font-weight:bold; font-size:17px; color:#2054ad;");
        top->addWidget(title, 1);
        button(top, "x", "Закрыть навигацию", [this] { outlineButton->click(); });
        outline->setHeaderHidden(true);
        outline->setIndentation(13);
        outline->setRootIsDecorated(true);
        outline->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        outline->setTextElideMode(Qt::ElideRight);
        outlineHelp->setWordWrap(true);
        outlineSearch->setClearButtonEnabled(true);
        outlineSearch->setPlaceholderText("Поиск по заголовкам");
        col->addWidget(outlineSearch);
        connect(outlineSearch, &QLineEdit::textChanged, this, [this] { filterOutline(); });
        outlineHelp->setStyleSheet("color:#52657e; padding:8px 8px 0 0;");
        col->addWidget(outlineHelp);
        col->addWidget(outline, 1);
        auto jump = [this](QTreeWidgetItem *item, int) {
            auto pos = item->data(0, Qt::UserRole).toInt();
            if (pos >= edit->document()->characterCount())
                return;
            auto cursor = edit->textCursor();
            cursor.setPosition(pos);
            edit->setTextCursor(cursor);
            paper->focusEditor();
            paper->reveal();
        };
        connect(outline, &QTreeWidget::itemClicked, this, jump);
        connect(outline, &QTreeWidget::itemActivated, this, jump);
        connect(outlineSearch, &QLineEdit::returnPressed, this, [this, jump] {
            auto text = outlineSearch->text().trimmed();
            QTreeWidgetItemIterator it(outline, QTreeWidgetItemIterator::NotHidden);
            for (; *it; ++it) {
                if ((*it)->text(0).contains(text, Qt::CaseInsensitive)) {
                    outline->setCurrentItem(*it);
                    jump(*it, 0);
                    break;
                }
            }
        });
        outlinePanel->hide();
    }
    void marks(bool on) {
        auto option = edit->document()->defaultTextOption();
        auto flags = option.flags();
        flags.setFlag(QTextOption::ShowTabsAndSpaces, on);
        flags.setFlag(QTextOption::ShowLineAndParagraphSeparators, on);
        option.setFlags(flags);
        edit->document()->setDefaultTextOption(option);
        edit->viewport()->update();
        paper->focusEditor();
    }
    void updatePage() {
        activePage = documentPage(edit->document());
        paper->resizePage();
        updateCounter();
        state->setText(edit->isReadOnly()
                           ? "Только чтение"
                           : metadata["format"].toString().toUpper() + "    •    " +
                                 activePage["paper"].toString("Свой формат").toUpper() +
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
        updateRulers();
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
        if (ok)
            jumpPage(n);
    }
    void jumpPage(int n) {
        if (!edit->paginated)
            togglePages(true);
        if (n > 0 && n <= edit->document()->pageCount()) {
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
            for (QString key : {"header", "footer"})
                settings[key] = activePage.value(key);
            setDocumentPage(edit->document(), settings);
            paper->focusEditor();
        }
    }
    void saveStories(const QByteArray &snapshot, const Array &edits, const QString &name) {
        if (edit->isReadOnly() || edits.isEmpty())
            throw QString("Нет доступных изменений.");
        if (!path.isEmpty() && QFileInfo(path) == QFileInfo(name))
            throw QString("Выберите другое имя для копии документа.");
        worker.run([&](Engine &) {
            Engine next;
            next.openBytes(snapshot);
            next.request({{"op", "word"}, {"edits", edits}});
            next.save(name);
        });
    }
    void editStories() {
        Array parts;
        QByteArray snapshot;
        templateSnapshot([&](Engine &doc) {
            parts = doc.request({{"op", "word_stories"}}).toArray();
            snapshot = doc.output("original");
        });
        StoryDialog dialog(this, parts, !edit->isReadOnly(), [&] {
            attempt([&] {
                auto base = path.isEmpty() ? QString("Документ") : QFileInfo(path).completeBaseName();
                auto name = destination(metadata["format"].toString("docx"), base + " — копия");
                if (!name.isEmpty()) {
                    saveStories(snapshot, dialog.edits(), name);
                    dialog.accept();
                    message("Сохранена копия — " + name);
                }
            });
        });
        dialog.exec();
        paper->focusEditor();
    }
    void pageText() {
        if (edit->isReadOnly())
            return;
        auto settings = documentPage(edit->document());
        QDialog dlg(this);
        dlg.setWindowTitle("Колонтитулы");
        auto form = new QFormLayout(&dlg);
        auto header = new QLineEdit(settings["header"].toString());
        auto footer = new QLineEdit(settings["footer"].toString());
        header->setMinimumWidth(310);
        auto numbers = new QCheckBox("Нумеровать страницы");
        numbers->setChecked(settings["page_numbers"].toBool());
        if (source) {
            auto existing = new QPushButton(glyph("file-text"), "Изменить исходные фрагменты…");
            existing->setAutoDefault(false);
            existing->setToolTip("Сохранить поля и оформление Word в отдельной копии");
            form->addRow(existing);
            auto check = [=] {
                existing->setEnabled(header->text() == settings["header"].toString()
                    && footer->text() == settings["footer"].toString()
                    && numbers->isChecked() == settings["page_numbers"].toBool());
            };
            connect(header, &QLineEdit::textChanged, &dlg, check);
            connect(footer, &QLineEdit::textChanged, &dlg, check);
            connect(numbers, &QCheckBox::toggled, &dlg, check);
            connect(existing, &QPushButton::clicked, &dlg, [&] {
                if (attempt([&] { editStories(); }))
                    dlg.reject();
            });
        }
        form->addRow("Верхний", header);
        form->addRow("Нижний", footer);
        form->addRow(numbers);
        auto buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
        form->addRow(buttons);
        connect(buttons, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
        connect(buttons, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
        if (dlg.exec() == QDialog::Accepted) {
            settings["header"] = header->text();
            settings["footer"] = footer->text();
            settings["page_numbers"] = numbers->isChecked();
            setDocumentPage(edit->document(), settings);
        }
        paper->focusEditor();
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
        paragraph::LineEditor lines(form, current);
        auto option = [&](QString title, int property, bool fallback = false) {
            auto box = new QCheckBox(title);
            box->setChecked(current.hasProperty(property) ? current.boolProperty(property) : fallback);
            form->addRow(box);
            return box;
        };
        auto keepNext = option("Не отрывать от следующего", paragraph::KeepNext);
        auto together = option("Не разрывать абзац", paragraph::KeepTogether);
        auto widows = option("Запрет висячих строк", paragraph::WidowControl, true);
        auto newPage = new QCheckBox("С новой страницы");
        newPage->setChecked(current.pageBreakPolicy() & QTextFormat::PageBreak_AlwaysBefore);
        form->addRow(newPage);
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
            lines.apply(format);
            format.setProperty(paragraph::KeepNext, keepNext->isChecked());
            format.setProperty(paragraph::KeepTogether, together->isChecked());
            format.setProperty(paragraph::WidowControl, widows->isChecked());
            format.setPageBreakPolicy(newPage->isChecked() ? QTextFormat::PageBreak_AlwaysBefore
                                                           : QTextFormat::PageBreak_Auto);
            cursor.mergeBlockFormat(format);
        }
        paper->focusEditor();
    }
    // Work on a second engine so failed edits, previews and unsuccessful writes
    // never mutate the last saved package, including its non-displayed parts.
    void build(Engine &engine, const WordDraft &draft) {
        engine.open({}, "docx");
        engine.request({{"op", "word"}, {"edits", draft.edits}});
        if (!draft.cellFormats.isEmpty())
            engine.request({{"op", "word"}, {"edits", draft.cellFormats}});
        if (!draft.pictures.isEmpty())
            engine.request({{"op", "insert_pictures"}, {"pictures", draft.encodedPictures()}});
        if (!draft.links.isEmpty())
            engine.request({{"op", "word"}, {"edits", draft.links}});
        if (!draft.comments.isEmpty())
            engine.request({{"op", "word"}, {"edits", draft.comments}});
    }
    void patch(Engine &engine, Engine &current, const Array &edits) {
        engine.openBytes(current.output("original"));
        if (!edits.isEmpty())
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

        auto save = [&](Engine &current, Engine &next) {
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
        };
        bool preserved = false;
        if (source) {
            WordSnapshot now(edit->document());
            auto changes = source->changes(now);
            if (changes) {
                worker.run([&](Engine &current) {
                    Engine next;
                    try {
                        patch(next, current, *changes);
                    } catch (const QString &error) {
                        for (auto edit : *changes)
                            if (edit.toObject()["op"] == "patch_comment")
                                throw QString("Не удалось изменить примечание в исходной разметке. "
                                              "Изменения остались в редакторе.\n") + error;
                        // Only a failed patch permits offering a simplified copy.
                        // A save error must propagate, never retry it as a new document.
                        return;
                    }
                    save(current, next);
                    preserved = true;
                });
            }
            if (preserved)
                source = std::move(now);
            else {
                if (metadata["format"] != "docx")
                    throw QString("В шаблоне или документе с макросами можно сохранить точечные "
                                  "правки текста и оформления. Сохраните исходную структуру документа.");
                if (!path.isEmpty() && QFileInfo(name) == QFileInfo(path))
                    throw QString("Эти правки требуют упрощённой копии. Выберите «Сохранить как» и новое имя.");
                if (QMessageBox::warning(this, "Упрощённая копия",
                                         "Blue не может сохранить эти правки в исходной разметке. "
                                         "Рисунки, видимые в тексте, будут записаны как PNG. Плавающие "
                                         "и скрытые рисунки, поля, примечания, исправления и оформление "
                                         "ячеек могут пропасть. Создать упрощённую копию?",
                                         QMessageBox::Yes | QMessageBox::Cancel, QMessageBox::Cancel)
                    != QMessageBox::Yes)
                    throw QString("Сохранение отменено. Правки остались в редакторе.");
            }
        }
        if (!preserved) {
            const auto edits = wordEdits(edit->document(), metadata);
            worker.run([&](Engine &current) {
                Engine next;
                build(next, edits);
                save(current, next);
            });
            source.reset();
            unanchoredComments = {};
        }
        auto comments = currentComments();
        metadata["comment_entries"] = comments;
        metadata["comments"] = comments.size();
        showComments();
        imported = false;
        warning->setVisible(preserved);
        if (preserved)
            warning->setText("Сохранена копия с исходной разметкой. В редакторе видны не все объекты.");
        edit->document()->setModified(false);
    }
    // Page count and raster/PDF export must use exactly the same projection.
    void templateSnapshot(const std::function<void(Engine &)> &use) override {
        // An imported template must not silently lose objects or macros
        // through a simplified conversion.
        if (source && modified) {
            const auto changes = source->changes(WordSnapshot(edit->document()));
            if (!changes)
                throw QString("Сначала сохраните структурные изменения в отдельный документ.");
            worker.run([&](Engine &current) {
                Engine next;
                patch(next, current, *changes);
                use(next);
            });
        } else {
            withOutput(use);
        }
    }
    void withOutput(const std::function<void(Engine &)> &use) {
        if (!modified) {
            worker.run(use);
            return;
        }
        if (source) {
            bool rendered = false;
            auto changes = source->changes(WordSnapshot(edit->document()));
            if (changes)
                worker.run([&](Engine &current) {
                    Engine temp;
                    try {
                        patch(temp, current, *changes);
                    } catch (const QString &) {
                        return;
                    }
                    use(temp);
                    rendered = true;
                });
            if (rendered)
                return;
            warning->setText("Упрощённый вывод. Плавающие рисунки, поля и часть оформления могут отсутствовать.");
        }
        const auto draft = wordEdits(edit->document(), metadata);
        worker.run([&](Engine &) {
            Engine temp;
            build(temp, draft);
            use(temp);
        });
    }
    QByteArray render(const QString &format, int page = 0) {
        QByteArray data;
        withOutput([&](Engine &doc) { data = doc.output(format, page); });
        return data;
    }
    void preview() {
        int total = 0;
        withOutput([&](Engine &doc) { total = doc.request({{"op", "pages"}}).toInt(); });
        previewPages(total, [this](int n) { return render("png", n); },
                     [this] { return render("pdf"); });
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
    void stopPainter() {
        if (edit->painting)
            statusBar()->clearMessage();
        pinned = false;
        edit->painting = false;
        paintButton->setChecked(false);
        edit->viewport()->setCursor(Qt::IBeamCursor);
    }
    void copyStyle(bool arm, bool keep = false) {
        stopPainter();
        if (edit->isReadOnly())
            return;
        sample = editing::sample(edit->textCursor());
        if (!sample) {
            message("Поставьте курсор в текст или выделите образец в одной ячейке.");
            return;
        }
        if (arm) {
            pinned = keep;
            edit->painting = true;
            paintButton->setChecked(true);
            edit->viewport()->setCursor(Qt::CrossCursor);
            statusBar()->showMessage(keep ? "Формат закреплён. Выделяйте текст. Esc — закончить."
                                          : "Выделите текст или нажмите на слово. Esc — отменить.");
        } else {
            message("Формат скопирован. Выделите текст и нажмите Ctrl+Alt+V.");
        }
        paper->focusEditor();
    }
    void pasteStyle() {
        if (edit->isReadOnly())
            return;
        if (!sample) {
            message("Сначала скопируйте формат с помощью Ctrl+Shift+C.");
            return;
        }
        auto cursor = editing::target(edit->textCursor());
        if (!cursor.hasSelection() || !editing::applySample(cursor, *sample)) {
            message("Выберите текст для оформления.");
            return;
        }
        edit->setTextCursor(cursor);
        if (!pinned)
            stopPainter();
        paper->focusEditor();
        sync();
    }
    bool eventFilter(QObject *watched, QEvent *event) override {
        if (watched == detail && event->type() == QEvent::MouseButtonRelease &&
            static_cast<QMouseEvent *>(event)->button() == Qt::LeftButton) {
            showStatistics();
            return true;
        }
        if (watched == paintButton && event->type() == QEvent::MouseButtonDblClick &&
            static_cast<QMouseEvent *>(event)->button() == Qt::LeftButton) {
            copyStyle(true, true);
            return true;
        }
        return OfficeWindow::eventFilter(watched, event);
    }
    void changeCase(editing::LetterCase mode) {
        if (edit->isReadOnly())
            return;
        auto cursor = editing::target(edit->textCursor());
        if (cursor.hasSelection())
            edit->setTextCursor(editing::changeCase(cursor, mode));
        paper->focusEditor();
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
        const auto style = settings.take("paragraph_style").toString();
        cursor.beginEditBlock();
        if (!style.isEmpty() && !cursor.currentTable()) {
            QTextBlockFormat block;
            block.setProperty(paragraph::Style, style);
            block.setProperty(paragraph::KeepNext, paragraph::level(style) != 0);
            cursor.mergeBlockFormat(block);
            if (!cursor.hasComplexSelection()) {
                const int start = cursor.document()->findBlock(cursor.selectionStart()).position();
                const int end = cursor.hasSelection() ? cursor.selectionEnd() - 1 : cursor.position();
                const auto last = cursor.document()->findBlock(end);
                cursor.setPosition(start);
                cursor.setPosition(last.position() + last.length() - 1, QTextCursor::KeepAnchor);
            }
        } else if (!cursor.hasSelection()) {
            cursor.movePosition(QTextCursor::StartOfBlock);
            cursor.movePosition(QTextCursor::EndOfBlock, QTextCursor::KeepAnchor);
        }
        auto fmt = character(settings);
        if (!cursor.hasSelection())
            edit->mergeCurrentCharFormat(fmt);
        else
            cursor.mergeCharFormat(fmt);
        cursor.endEditBlock();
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
    void hyperlink() {
        if (edit->isReadOnly())
            return;
        auto cursor = edit->textCursor();
        const auto block = cursor.block();
        if (cursor.currentTable() || cursor.hasComplexSelection() ||
            cursor.document()->findBlock(cursor.selectionStart()) !=
                cursor.document()->findBlock(cursor.selectionEnd()) ||
            block.text().contains(QChar::ObjectReplacementCharacter) ||
            block.text().contains(QChar::LineSeparator)) {
            message("Выберите фрагмент одного абзаца без таблиц, уравнений и рисунков.");
            return;
        }
        const int start = cursor.selectionStart() - block.position();
        const int end = cursor.selectionEnd() - block.position();
        WordLink current;
        for (const auto &link : wordLinks(block)) {
            if (start >= link.end || (start < end ? end <= link.start : start < link.start))
                continue;
            if (start < link.start || end > link.end) {
                message("Выберите одну ссылку целиком либо текст без ссылок.");
                return;
            }
            current = link;
            cursor.setPosition(block.position() + link.start);
            cursor.setPosition(block.position() + link.end, QTextCursor::KeepAnchor);
            break;
        }
        for (auto note : wordComments(block))
            if (start < note.value("end").toInt() && end > note.value("start").toInt()) {
                message("Выберите фрагмент без примечаний.");
                return;
            }
        if (cursor.selectedText().trimmed().isEmpty()) {
            message("Выделите текст или установите курсор внутри ссылки и нажмите Ctrl+K.");
            return;
        }
        const bool insert = current.url.isEmpty();
        QDialog dialog(this);
        dialog.setObjectName("hyperlinkEditor");
        dialog.setWindowTitle(insert ? "Вставить ссылку" : "Изменить ссылку");
        auto form = new QFormLayout(&dialog);
        auto preview = new QLabel;
        preview->setTextFormat(Qt::PlainText);
        preview->setText(preview->fontMetrics().elidedText(cursor.selectedText(), Qt::ElideRight, 390));
        form->addRow("Текст", preview);
        auto address = new QLineEdit(insert ? wordLinkUrl(cursor.selectedText()) : current.url);
        address->setObjectName("address");
        address->setMinimumWidth(390);
        address->setPlaceholderText("https://example.org");
        address->selectAll();
        form->addRow("Адрес", address);
        form->addRow(new QLabel("Допустимы адреса http://, https:// и mailto:."));
        auto buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
        auto apply = buttons->button(QDialogButtonBox::Ok);
        apply->setText(insert ? "Вставить" : "Применить");
        apply->setDefault(true);
        auto validate = [=] { apply->setEnabled(!wordLinkUrl(address->text().trimmed()).isEmpty()); };
        connect(address, &QLineEdit::textChanged, &dialog, validate);
        validate();
        connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
        connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
        bool remove = false;
        if (!insert) {
            auto unlink = buttons->addButton("Удалить ссылку", QDialogButtonBox::ResetRole);
            unlink->setObjectName("unlink");
            connect(unlink, &QPushButton::clicked, &dialog, [&] {
                remove = true;
                dialog.accept();
            });
        }
        form->addRow(buttons);
        if (dialog.exec() != QDialog::Accepted)
            return;
        const auto url = remove ? QString() : wordLinkUrl(address->text().trimmed());
        if ((!remove && url.isEmpty()) || current.url == url)
            return;
        QTextCharFormat patch;
        patch.setAnchor(!remove);
        patch.setAnchorHref(url);
        patch.setProperty(paragraph::LinkId,
                          insert ? QUuid::createUuid().toString() : remove ? QString() : current.id);
        const QColor linkColor("#0563c1");
        if (insert) {
            patch.setFontUnderline(true);
            patch.setForeground(linkColor);
        } else if (remove && cursor.charFormat().foreground().color() == linkColor) {
            patch.setForeground(QBrush(Qt::NoBrush));
            patch.setFontUnderline(false);
        }
        cursor.mergeCharFormat(patch);
        edit->setTextCursor(cursor);
        paper->focusEditor();
    }
    void equation(QTextCursor cursor) {
        if (edit->isReadOnly())
            return;
        if (cursor.currentTable() || cursor.hasComplexSelection())
            throw QString("Уравнения доступны в основном тексте вне таблицы.");
        auto block = cursor.block();
        for (auto f = block.begin(); !f.atEnd(); ++f)
            if (f.fragment().charFormat().isImageFormat())
                throw QString("Разместите рисунок и уравнение в разных абзацах.");
        QString source = cursor.selectedText();
        if (source == QString(QChar::ObjectReplacementCharacter) &&
            equations::isEquation(cursor.charFormat()))
            source = cursor.charFormat().stringProperty(equations::Source);
        auto expr = equations::edit(this, worker, source, equations::isEquation(cursor.charFormat()) &&
                                     cursor.charFormat().boolProperty(equations::Limited));
        if (!expr.isEmpty()) {
            cursor.beginEditBlock();
            equations::insert(cursor, expr);
            cursor.endEditBlock();
            edit->setTextCursor(cursor);
            paper->reveal();
        }
        paper->focusEditor();
    }
    void placePicture(QTextCursor cursor, pictures::Source input, bool replace = false) {
        if (edit->isReadOnly())
            return;
        if (metadata["format"] != "docx")
            throw QString("Вставка и изменение рисунков доступны в DOCX.");
        if (cursor.currentTable() || cursor.currentList() || cursor.hasComplexSelection() ||
            cursor.document()->findBlock(cursor.selectionStart()) !=
                cursor.document()->findBlock(cursor.selectionEnd()))
            throw QString("Выберите место внутри одного обычного абзаца вне таблицы и списка.");
        auto block = cursor.block();
        for (auto f = block.begin(); !f.atEnd(); ++f)
            if (equations::isEquation(f.fragment().charFormat()))
                throw QString("Разместите рисунок и уравнение в разных абзацах.");
        auto draft = wordEdits(edit->document(), metadata);
        // Replacing a picture, including pasting over a selection, mustn't
        // count the old image against the exported document's limits.
        auto &pending = draft.pictures;
        for (int i = pending.size() - 1; i >= 0; --i)
            if (pending.at(i).position >= cursor.selectionStart() && pending.at(i).position < cursor.selectionEnd())
                pending.removeAt(i);
        auto &image = input.pixels;
        worker.run([&](Engine &) {
            if (!input.file.isEmpty())
                image = loadPictureFile(input.file);
            else if (!input.encoded.isEmpty())
                image = loadPictureBytes(std::move(input.encoded));
            qint64 pixels = qint64(image.width()) * image.height();
            if (image.isNull() || image.width() > 4096 || image.height() > 4096 || pixels > 8'000'000)
                throw QString("Выберите рисунок до 8 мегапикселей и не более 4096 пикселей по каждой стороне.");
            // Deleted objects still need their resources for Undo.
            if (picturePixels + pixels > 40'000'000)
                throw QString("В памяти редактора слишком много рисунков. Сохраните документ и откройте его снова.");
            image = image.convertToFormat(QImage::Format_ARGB32_Premultiplied);
            image.setDevicePixelRatio(1);
            pending.append(WordDraft::Picture{0, 0, image.size(), image});
            draft.encodedPictures();
        });
        auto size = input.extent.isEmpty() ? image.size() : input.extent;
        if (replace && input.extent.isEmpty())
            size.scale(pictures::fromSelection(cursor).extent, Qt::KeepAspectRatio);
        size = pictures::fit(size, edit->pictureArea());
        QTextImageFormat format;
        format.setName("blue-picture:/" + QUuid::createUuid().toString(QUuid::WithoutBraces));
        format.setWidth(size.width());
        format.setHeight(size.height());
        edit->document()->addResource(QTextDocument::ImageResource, QUrl(format.name()), image);
        picturePixels += qint64(image.width()) * image.height();
        auto previous = cursor.charFormat();
        cursor.beginEditBlock();
        cursor.removeSelectedText();
        if (input.paragraphAlignment) {
            QTextBlockFormat block;
            block.setAlignment(*input.paragraphAlignment);
            cursor.mergeBlockFormat(block);
        }
        cursor.insertImage(format);
        cursor.endEditBlock();
        if (replace)
            cursor.setPosition(cursor.position() - 1, QTextCursor::KeepAnchor);
        else
            cursor.setCharFormat(previous.isImageFormat() ? QTextCharFormat() : previous);
        edit->setTextCursor(cursor);
        paper->focusEditor();
        paper->reveal();
    }
    void picture(QString filename = {}, QTextCursor replace = {}) {
        if (edit->isReadOnly())
            return;
        if (filename.isEmpty())
            filename = QFileDialog::getOpenFileName(this, replace.isNull() ? "Вставить рисунок" : "Заменить рисунок",
                                                    {}, "Рисунки (*.png *.jpg *.jpeg *.PNG *.JPG *.JPEG)");
        if (filename.isEmpty())
            return;
        pictures::Source input;
        input.file = filename;
        placePicture(replace.isNull() ? edit->textCursor() : replace, input, !replace.isNull());
    }
    void pictureTools(QTextCursor cursor) {
        if (edit->isReadOnly())
            return;
        auto before = pictures::fromSelection(cursor);
        auto result = pictures::edit(this, before, edit->pictureArea());
        if (!result)
            return;
        if (result->pixels.cacheKey() != before.pixels.cacheKey()) {
            placePicture(cursor, *result, true);
            return;
        }
        cursor.beginEditBlock();
        if (result->paragraphAlignment) {
            QTextBlockFormat block;
            block.setAlignment(*result->paragraphAlignment);
            cursor.mergeBlockFormat(block);
        }
        if (before.extent != result->extent) {
            auto format = cursor.charFormat().toImageFormat();
            format.setWidth(result->extent.width());
            format.setHeight(result->extent.height());
            cursor.setCharFormat(format);
        }
        cursor.endEditBlock();
        edit->setTextCursor(cursor);
        paper->focusEditor();
    }
    void exportPicture(QTextCursor cursor, QString name = {}) {
        auto image = pictures::fromSelection(cursor).pixels;
        if (image.isNull())
            throw QString("Выберите рисунок для сохранения.");
        if (name.isEmpty())
            name = destination("png", "Рисунок");
        if (name.isEmpty())
            return;
        worker.run([&](Engine &) {
            // Export the stored pixels, independently of page size and zoom.
            QImage view(image.constBits(), image.width(), image.height(), image.bytesPerLine(), image.format());
            QByteArray png;
            QBuffer output(&png);
            if (!output.open(QIODevice::WriteOnly) || !view.save(&output, "PNG"))
                throw QString("Не удалось преобразовать рисунок в PNG.");
            writeBytes(name, png);
        });
        message("Рисунок сохранён в PNG");
    }
    void pictureMenu(QMenu *menu, QTextCursor pictureCursor) {
        if (pictureCursor.isNull())
            return;
        menu->addSeparator();
        menu->addAction(glyph("copy"), "Копировать рисунок", this, [pictureCursor] {
            if (auto data = pictures::copy(pictureCursor))
                QApplication::clipboard()->setMimeData(data);
        });
        menu->addAction(glyph("file-down"), "Сохранить как PNG…", this,
                        [this, pictureCursor] { attempt([&] { exportPicture(pictureCursor); }); });
        if (edit->isReadOnly())
            return;
        menu->addAction(glyph("scaling"), "Формат рисунка…", this,
                        [this, pictureCursor] { edit->resizePicture(pictureCursor); });
        menu->addAction(glyph("blue-picture"), "Заменить рисунок из файла…", this,
                        [this, pictureCursor] { attempt([&] { picture({}, pictureCursor); }); });
        menu->addAction(glyph("clipboard-paste"), "Заменить рисунок из буфера", this, [this, pictureCursor] {
            attempt([&] {
                auto source = pictures::fromClipboard(QApplication::clipboard()->mimeData());
                source.extent = {};
                placePicture(pictureCursor, source, true);
            });
        })->setEnabled(pictures::available(QApplication::clipboard()->mimeData()));
        menu->addAction(glyph("eraser"), "Удалить рисунок", this, [this, pictureCursor]() mutable {
            if (!edit->isReadOnly()) {
                pictureCursor.removeSelectedText();
                edit->setTextCursor(pictureCursor);
                paper->focusEditor();
            }
        });
    }
    void table(QTextCursor target = {}) {
        if (edit->isReadOnly())
            return;
        auto cursor = target.isNull() ? edit->textCursor() : target;
        auto grid = cursor.currentTable();
        if (!grid && cursor.hasComplexSelection())
            return;
        auto choice = blueTable::dialog(this, grid);
        if (!choice)
            return;
        cursor.beginEditBlock();
        if (!grid)
            grid = cursor.insertTable(choice->rows, choice->columns, tableStyle());
        blueTable::apply(grid, choice->style);
        cursor.endEditBlock();
        edit->setTextCursor(cursor);
        paper->focusEditor();
        paper->reveal();
    }
    void insertSymbol(QString symbol, bool pair = false) {
        auto cursor = edit->textCursor();
        if (edit->isReadOnly() || cursor.hasComplexSelection())
            return;
        if (!pair) {
            cursor.beginEditBlock();
            cursor.insertText(symbol, edit->currentCharFormat());
            cursor.endEditBlock();
            edit->setTextCursor(cursor);
        } else {
            // Insert the closing quote first to keep the selection's runs,
            // links and inline objects intact.
            const int start = cursor.selectionStart();
            const int end = cursor.selectionEnd();
            cursor.beginEditBlock();
            cursor.setPosition(end);
            cursor.insertText(symbol.right(1));
            cursor.setPosition(start);
            cursor.insertText(symbol.left(1));
            cursor.endEditBlock();
            cursor.setPosition(start + 1);
            cursor.setPosition(end + 1, QTextCursor::KeepAnchor);
            edit->setTextCursor(cursor);
        }
        paper->focusEditor();
    }
    static constexpr int matchLimit = 1000;
    void updateMatchCount() {
        if (needle->text().isEmpty() || searchTimer.isActive()) {
            matchCount->clear();
            return;
        }
        auto cursor = edit->textCursor();
        int start = cursor.selectionStart();
        auto it = std::lower_bound(matchOffsets.cbegin(), matchOffsets.cend(), start);
        QString total = matchOffsets.size() > matchLimit ? QString::number(matchLimit) + "+"
                                                         : QString::number(matchOffsets.size());
        if (it != matchOffsets.cend() && *it == start && cursor.selectionEnd() == start + needle->text().size())
            matchCount->setText(QString("%1 из %2").arg(1 + int(it - matchOffsets.cbegin())).arg(total));
        else
            matchCount->setText("Найдено " + total);
    }
    void refreshMatches() {
        searchTimer.stop();
        matchMarks.clear();
        matchOffsets.clear();
        const auto text = needle->text();
        if (findBar->isVisible() && !text.isEmpty()) {
            const auto flags = findFlags();
            int offset = 0;
            // Keep the live preview bounded. Find and Replace All still
            // traverse the entire document, even for one-letter queries.
            while (matchOffsets.size() <= matchLimit) {
                auto match = edit->document()->find(text, offset, flags);
                if (match.isNull())
                    break;
                matchOffsets.append(match.selectionStart());
                offset = match.selectionEnd();
                if (matchMarks.size() < 250) {
                    QTextEdit::ExtraSelection mark;
                    mark.cursor = match;
                    mark.format.setBackground(QColor("#bde7ff"));
                    mark.format.setForeground(QColor("#173556"));
                    matchMarks.append(mark);
                }
            }
        }
        edit->setExtraSelections(commentMarks + matchMarks);
        updateMatchCount();
    }
    void scheduleMatches() {
        if (findBar->isVisible()) {
            matchCount->clear();
            searchTimer.start(130);
        }
    }
    void showFind(bool withReplace = false) {
        findBar->show();
        toggleReplace->setChecked(withReplace);
        auto cursor = edit->textCursor();
        if (cursor.hasSelection() && !cursor.hasComplexSelection() &&
            cursor.selectionEnd() - cursor.selectionStart() <= 1024 &&
            cursor.document()->findBlock(cursor.selectionStart()) ==
                cursor.document()->findBlock(cursor.selectionEnd()) &&
            !cursor.selectedText().contains(QChar::ObjectReplacementCharacter))
            needle->setText(cursor.selectedText());
        scheduleMatches();
        needle->setFocus();
        needle->selectAll();
    }
    QTextDocument::FindFlags findFlags() const {
        QTextDocument::FindFlags flags;
        flags.setFlag(QTextDocument::FindCaseSensitively, matchCase->isChecked());
        flags.setFlag(QTextDocument::FindWholeWords, wholeWords->isChecked());
        return flags;
    }
    void find(bool backwards = false) {
        if (needle->text().isEmpty())
            return;
        auto flags = findFlags();
        flags.setFlag(QTextDocument::FindBackward, backwards);
        auto doc = edit->document();
        auto cursor = edit->textCursor();
        int from = backwards ? cursor.selectionStart() : cursor.selectionEnd();
        auto found = doc->find(needle->text(), from, flags);
        if (found.isNull())
            found = doc->find(needle->text(), backwards ? doc->characterCount() - 1 : 0, flags);
        if (found.isNull()) {
            message("Совпадений нет");
            return;
        }
        edit->setTextCursor(found);
        paper->reveal();
    }
    int replaceAll() {
        const auto search = needle->text();
        if (edit->isReadOnly() || search.isEmpty() || search.contains(QChar::ObjectReplacementCharacter))
            return 0;
        const auto value = replacement->text();
        const auto flags = findFlags();
        auto doc = edit->document();
        QTextCursor transaction(doc);
        int start = 0, count = 0;
        transaction.beginEditBlock();
        for (;;) {
            auto match = doc->find(search, start, flags);
            if (match.isNull())
                break;
            if (value.isEmpty())
                match.removeSelectedText();
            else
                match.insertText(value);
            start = match.position();
            ++count;
        }
        transaction.endEditBlock();
        message(count ? QString("Выполнено замен — %1").arg(count) : QString("Совпадений нет"));
        return count;
    }
    void findTools() {
        auto panel = column(findBar, 5);
        panel->setContentsMargins(15, 6, 15, 6);
        auto line = row(nullptr, 6);
        panel->addLayout(line);
        panel->addWidget(replaceRow);
        auto controls = row(replaceRow, 6);
        replaceRow->hide();
        toggleReplace->setCheckable(true);
        toggleReplace->setToolTip("Показать или скрыть замену (Ctrl+H)");
        connect(toggleReplace, &QPushButton::toggled, replaceRow, &QWidget::setVisible);
        needle->setPlaceholderText("Найти");
        replacement->setPlaceholderText("Заменить на");
        needle->setClearButtonEnabled(true);
        replacement->setClearButtonEnabled(true);
        line->addWidget(needle, 1);
        line->addWidget(matchCount);
        needle->setAccessibleName("Найти");
        replacement->setAccessibleName("Заменить на");
        auto previous = new QPushButton("Назад"), next = new QPushButton("Далее");
        line->addWidget(previous);
        line->addWidget(next);
        line->addWidget(matchCase);
        line->addWidget(wholeWords);
        line->addWidget(toggleReplace);
        controls->addWidget(replacement, 1);
        auto replace = new QPushButton("Заменить"), all = new QPushButton("Заменить всё");
        controls->addWidget(replace);
        controls->addWidget(all);
        searchTimer.setSingleShot(true);
        connect(&searchTimer, &QTimer::timeout, this, &Blue::refreshMatches);
        connect(needle, &QLineEdit::textChanged, this, &Blue::scheduleMatches);
        connect(edit, &QTextEdit::textChanged, this, &Blue::scheduleMatches);
        connect(matchCase, &QCheckBox::toggled, this, &Blue::scheduleMatches);
        connect(wholeWords, &QCheckBox::toggled, this, &Blue::scheduleMatches);
        connect(edit, &QTextEdit::selectionChanged, this, [this] {
            if (findBar->isVisible())
                updateMatchCount();
        });
        connect(previous, &QPushButton::clicked, this, [this] { find(true); });
        connect(next, &QPushButton::clicked, this, [this] { find(); });
        connect(needle, &QLineEdit::returnPressed, this, [this] {
            find(QApplication::keyboardModifiers().testFlag(Qt::ShiftModifier));
        });
        connect(replacement, &QLineEdit::returnPressed, replace, &QPushButton::click);
        connect(all, &QPushButton::clicked, this, [this] { replaceAll(); });
        connect(replace, &QPushButton::clicked, this, [this] {
            auto c = edit->textCursor();
            if (!edit->isReadOnly() && c.hasSelection() && !needle->text().isEmpty() &&
                !needle->text().contains(QChar::ObjectReplacementCharacter)) {
                auto selected = edit->document()->find(needle->text(), c.selectionStart(), findFlags());
                if (!selected.isNull() && selected.selectionStart() == c.selectionStart() &&
                    selected.selectionEnd() == c.selectionEnd()) {
                    if (replacement->text().isEmpty())
                        c.removeSelectedText();
                    else
                        c.insertText(replacement->text());
                }
            }
            find();
        });
        auto close = [this] {
            findBar->hide();
            refreshMatches();
            paper->focusEditor();
        };
        button(line, "x", "Закрыть поиск", close);
        shortcut(QKeySequence::Find, [this] { showFind(); });
        shortcut(QKeySequence("F3"), [this] { find(); });
        shortcut(QKeySequence("Shift+F3"), [this] {
            if (findBar->isVisible())
                find(true);
            else
                changeCase(editing::LetterCase::Cycle);
        });
        shortcut(QKeySequence("Ctrl+H"), [this] {
            showFind(true);
            replacement->setFocus();
            replacement->selectAll();
        });
        shortcut(Qt::Key_Escape, [this, close] {
            if (edit->cancelPictureDrag() || edit->cancelTableDrag())
                return;
            if (edit->painting)
                stopPainter();
            else
                close();
        });
        body->addWidget(findBar);
        findBar->hide();
    }
    void textTools();
    void cleanSpaces();
    void convertTextTable(bool intoTable);
    void reorderParagraphs(QString op);
    void tools() {
        auto home = tab("Главная");
        auto paste = clipboardGroup(
            home, [this] { edit->paste(); }, [this] { edit->cut(); }, [this] { edit->copy(); });
        paste->addAction("С исходным оформлением     Ctrl+V", edit, &QTextEdit::paste);
        paste->addAction("Только текст     Ctrl+Shift+V", edit, &TextEditor::plainPaste);
        edit->pastePicture = [this](const QMimeData *data) {
            attempt([&] { placePicture(edit->textCursor(), pictures::fromClipboard(data)); });
        };
        edit->duplicatePicture = [this](QTextCursor target, pictures::Source image) {
            attempt([&] { placePicture(target, image, true); });
        };
        edit->resizePicture = [this](QTextCursor cursor) { attempt([&] { pictureTools(cursor); }); };
        edit->pictureActions = [this](QMenu *menu, QTextCursor cursor) { pictureMenu(menu, cursor); };
        auto pasteImage = [this] { edit->pastePicture(QApplication::clipboard()->mimeData()); };
        paste->addAction(glyph("blue-picture"), "Как рисунок", this, pasteImage);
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
        auto resizeText = [this](int delta) {
            editing::changeSize(edit, delta);
            paper->focusEditor();
            sync();
        };
        auto increase = button(line, "plus", "Увеличить шрифт (Ctrl+])", [=] { resizeText(1); });
        auto decrease = button(line, "minus", "Уменьшить шрифт (Ctrl+[)", [=] { resizeText(-1); });
        shortcut(QKeySequence("Ctrl+]"), [increase] { increase->click(); });
        shortcut(QKeySequence("Ctrl+["), [decrease] { decrease->click(); });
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
        auto applyColor = [this](QColor color) {
            if (color.isValid()) {
                QTextCharFormat f;
                f.setForeground(color);
                apply(f);
            }
        };
        auto customColor = [this, applyColor] {
            applyColor(QColorDialog::getColor(edit->textColor(), this, "Цвет текста"));
        };
        auto textColor = button(r, "palette", "Цвет текста", customColor, false, false, "#c53746");
        OfficeColors::install(textColor, applyColor, customColor);
        auto clearFormat = button(r, "eraser", "Очистить оформление", [this] {
            if (!edit->isReadOnly()) {
                auto cursor = edit->textCursor();
                if (cursor.hasSelection())
                    editing::applySample(cursor, {});
                else
                    edit->setCurrentCharFormat({});
            }
        });
        paintButton = button(r, "blue-painter", "Формат по образцу", [this] {
            if (edit->painting)
                stopPainter();
            else
                copyStyle(true);
        }, false, true);
        paintButton->setToolTip("Формат по образцу. Двойной щелчок закрепляет кисть. Esc — закончить.");
        paintButton->installEventFilter(this);
        edit->applyPaint = [this] { pasteStyle(); };
        shortcut(QKeySequence("Ctrl+Shift+C"), [this] { copyStyle(false); });
        shortcut(QKeySequence("Ctrl+Alt+V"), [this] { pasteStyle(); });
        paste->addSeparator();
        paste->addAction("Копировать формат     Ctrl+Shift+C", this, [this] { copyStyle(false); });
        paste->addAction("Применить формат     Ctrl+Alt+V", this, [this] { pasteStyle(); });
        auto casing = button(r, "case-sensitive", "Изменить регистр", [] {});
        auto cases = new QMenu(casing);
        casing->setMenu(cases);
        casing->setPopupMode(QToolButton::InstantPopup);
        casing->setToolTip("Изменить регистр (Shift+F3)");
        using Case = editing::LetterCase;
        cases->addAction("строчные", this, [this] { changeCase(Case::Lower); });
        cases->addAction("ПРОПИСНЫЕ", this, [this] { changeCase(Case::Upper); });
        cases->addAction("Каждое Слово С Заглавной", this, [this] { changeCase(Case::Title); });
        shortcut(QKeySequence("Ctrl+Space"), [clearFormat] { clearFormat->click(); });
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
        marksButton = button(r, "pilcrow", "Непечатаемые знаки (Ctrl+Shift+8)",
                             [this] { marks(marksButton->isChecked()); }, false, true);
        shortcut(QKeySequence("Ctrl+Shift+8"), [this] { marksButton->click(); });
        auto setSpacing = [this, spacing](int i) {
            if (edit->isReadOnly())
                return;
            QTextBlockFormat fmt;
            fmt.setLineHeight(QList<int>{100, 115, 150, 200}.at(i), QTextBlockFormat::ProportionalHeight);
            edit->textCursor().mergeBlockFormat(fmt);
            spacing->setCurrentIndex(i);
            paper->focusEditor();
        };
        connect(spacing, QOverload<int>::of(&QComboBox::activated), this, setSpacing);
        shortcut(QKeySequence("Ctrl+1"), [setSpacing] { setSpacing(0); });
        shortcut(QKeySequence("Ctrl+5"), [setSpacing] { setSpacing(2); });
        shortcut(QKeySequence("Ctrl+2"), [setSpacing] { setSpacing(3); });
        r = row();
        para->addLayout(r);
        auto align = [&](Qt::AlignmentFlag a, QString icon, QString text, QString key) {
            alignButtons[a] = button(
                r, icon, text,
                [this, a] {
                    if (!edit->isReadOnly())
                        edit->setAlignment(a == Qt::AlignLeft || !alignButtons[a]->isChecked()
                                               ? Qt::AlignLeft : a);
                    sync();
                },
                false, true);
            shortcut(QKeySequence(key), [this, a] { alignButtons[a]->click(); });
        };
        align(Qt::AlignLeft, "align-left", "По левому краю", "Ctrl+L");
        align(Qt::AlignHCenter, "align-center", "По центру", "Ctrl+E");
        align(Qt::AlignRight, "align-right", "По правому краю", "Ctrl+R");
        align(Qt::AlignJustify, "align-justify", "По ширине", "Ctrl+J");
        auto shiftMargin = [this](int delta) {
            editing::indent(edit, delta);
            ruler->update();
            paper->focusEditor();
        };
        auto reduce = button(r, "blue-outdent", "Уменьшить отступ (Ctrl+Shift+M)", [=] { shiftMargin(-1); });
        auto indent = button(r, "blue-indent", "Увеличить отступ (Ctrl+M)", [=] { shiftMargin(1); });
        shortcut(QKeySequence("Ctrl+M"), [indent] { indent->click(); });
        shortcut(QKeySequence("Ctrl+Shift+M"), [reduce] { reduce->click(); });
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
            items[i].second["paragraph_style"] = i ? QString("Heading%1").arg(i) : QString("Normal");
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
        edit->editLink = [this] { attempt([this] { hyperlink(); }); };
        shortcut(QKeySequence("Ctrl+K"), [this] { hyperlink(); });
        auto link = button(group(insert, "Ссылки"), "blue-link", "Ссылка", [this] { hyperlink(); }, true);
        link->setToolTip("Ссылка (Ctrl+K)");
        edit->editEquation = [this](QTextCursor cursor) { attempt([&] { equation(cursor); }); };
        auto newEquation = [this] { equation(edit->textCursor()); };
        button(group(insert, "Математика"), "sigma", "Уравнение", newEquation, true);
        shortcut(QKeySequence("Alt+="), newEquation);
        auto splitButton = [](QToolButton *button, QMenu *menu) {
            button->setMenu(menu);
            button->setPopupMode(QToolButton::MenuButtonPopup);
            button->setMinimumWidth(button->fontMetrics().horizontalAdvance(button->text()) + 40);
        };
        auto imageButton = button(group(insert, "Иллюстрации"), "blue-picture", "Рисунок",
                                  [this] { picture(); }, true);
        auto images = new QMenu(imageButton);
        splitButton(imageButton, images);
        imageButton->setToolTip("Вставить рисунок. В меню доступны команды для выбранного рисунка.");
        connect(images, &QMenu::aboutToShow, this, [this, images, pasteImage] {
            images->clear();
            images->addAction("Рисунок из файла…", this, [this] { attempt([this] { picture(); }); })
                ->setEnabled(!edit->isReadOnly());
            images->addAction("Рисунок из буфера", this, pasteImage)
                ->setEnabled(!edit->isReadOnly() && pictures::available(QApplication::clipboard()->mimeData()));
            pictureMenu(images, TextEditor::pictureAt(edit->textCursor()));
        });
        edit->tableOptions = [this](QTextCursor cursor, int page) {
            attempt([&] {
                if (!edit->isReadOnly() && blueTable::options(this, cursor, page))
                    edit->setTextCursor(cursor);
                paper->focusEditor();
            });
        };
        edit->styleTable = [this](QTextCursor cursor) { attempt([&] { table(cursor); }); };
        auto tableButton = button(group(insert, "Таблицы"), "table-2", "Таблица", [this] { table(); }, true);
        tableButton->setToolTip("Вставить таблицу или изменить оформление текущей таблицы");
        auto tables = new QMenu(tableButton);
        splitButton(tableButton, tables);
        connect(tables, &QMenu::aboutToShow, this, [this, tables] {
            tables->clear();
            if (edit->textCursor().currentTable() && !edit->isReadOnly())
                edit->tableActions(tables, edit->textCursor());
            else
                tables->addAction("Вставить таблицу…", this, [this] { attempt([this] { table(); }); })
                    ->setEnabled(!edit->isReadOnly());
        });
        // Show only the tools for the current selection on the Home tab.
        // Keep all insert commands available independently on Insert.
        auto formatImage = button(home, "scaling", "Формат рисунка", [this] {
            auto cursor = TextEditor::pictureAt(edit->textCursor());
            if (!cursor.isNull())
                pictureTools(cursor);
        }, true);
        formatImage->setToolTip("Изменить размер и обрезать. Перетаскивайте рисунок за середину, "
                                "тяните за угол для масштаба или за сторону для ширины и высоты.");
        auto imageCommands = new QMenu(formatImage);
        splitButton(formatImage, imageCommands);
        connect(imageCommands, &QMenu::aboutToShow, this, [this, imageCommands] {
            imageCommands->clear();
            pictureMenu(imageCommands, TextEditor::pictureAt(edit->textCursor()));
        });
        auto formatTable = button(home, "settings-2", "Свойства таблицы", [this] {
            edit->tableOptions(edit->textCursor(), 0);
        }, true);
        formatTable->setText("Свойства");
        formatTable->setToolTip("Свойства таблицы. В меню доступны стили, вставка, удаление и автоподбор.");
        splitButton(formatTable, tables);
        auto borderTable = button(home, "grid-2x2", "Границы и заливка", [this] {
            edit->tableOptions(edit->textCursor(), 2);
        }, true);
        borderTable->setText("Границы");
        home->setAlignment(formatImage, Qt::AlignTop);
        home->setAlignment(formatTable, Qt::AlignTop);
        home->setAlignment(borderTable, Qt::AlignTop);
        auto context = [this, formatImage, formatTable, borderTable] {
            auto cursor = edit->textCursor();
            const bool image = !edit->isReadOnly() && !TextEditor::pictureAt(cursor).isNull();
            const bool grid = !edit->isReadOnly() && cursor.currentTable();
            formatImage->setVisible(image);
            formatTable->setVisible(grid);
            borderTable->setVisible(grid);
            formatImage->setEnabled(image);
            formatTable->setEnabled(grid);
            borderTable->setEnabled(grid);
        };
        connect(edit, &QTextEdit::cursorPositionChanged, this, context);
        connect(edit, &QTextEdit::selectionChanged, this, context);
        connect(edit, &QTextEdit::textChanged, this, context);
        context();
        auto textGroup = row();
        group(insert, "Текст")->addLayout(textGroup);
        button(
            textGroup, "calendar-days", "Дата",
            [this] {
                if (!edit->isReadOnly())
                    edit->insertPlainText(QDate::currentDate().toString("dd.MM.yyyy"));
            },
            true);
        auto symbols = button(textGroup, "text-quote", "Символы", [] {}, true);
        auto menu = new QMenu(symbols);
        symbols->setMenu(menu);
        symbols->setPopupMode(QToolButton::InstantPopup);
        auto quotes = [this, menu](QString title, QString pair) {
            menu->addAction(title, this, [this, pair] { insertSymbol(pair, true); });
        };
        quotes("« »   Кавычки-ёлочки", "«»");
        quotes("„ “   Кавычки-лапки", "„“");
        quotes("“ ”   Английские кавычки", "“”");
        menu->addSeparator();
        auto symbol = [this, menu](QString title, QString value, QString key = {}) {
            auto insert = [this, value] { insertSymbol(value); };
            menu->addAction(key.isEmpty() ? title : title + "\t" + key, this, insert);
            if (!key.isEmpty())
                shortcut(QKeySequence(key), insert);
        };
        symbol("Неразрывный пробел", QChar(0x00a0), "Ctrl+Shift+Space");
        symbol("‑   Неразрывный дефис", "‑", "Ctrl+Shift+-");
        symbol("—   Длинное тире", "—");
        symbol("–   Короткое тире", "–");
        symbol("…   Многоточие", "…");
        menu->addSeparator();
        symbol("№   Номер", "№");
        symbol("°   Градус", "°");
        symbol("±   Плюс-минус", "±");
        symbol("₽   Рубль", "₽");
        symbol("©   Авторское право", "©");
        button(
            group(insert, "Страницы"), "file-plus-2", "Разрыв страницы", [this] { edit->pageBreak(true); },
            true);
        button(group(insert, "Поля страницы"), "file-text", "Колонтитулы", [this] { pageText(); }, true);
        auto layout = tab("Разметка");
        button(
            group(layout, "Параметры страницы"), "ruler", "Поля и размер", [this] { pageSettings(); },
            true);
        button(
            group(layout, "Страница"), "between-horizontal-start", "Разрыв (Ctrl+Enter)",
            [this] { edit->pageBreak(true); }, true);
        button(
            group(layout, "Текущий абзац"), "eraser", "Снять разрыв", [this] { edit->pageBreak(false); },
            true);
        auto spacingGroup = row();
        group(layout, "Абзац")->addLayout(spacingGroup);
        button(spacingGroup, "pilcrow", "Отступы и интервалы", [this] { paragraphSettings(); }, true);
        button(spacingGroup, "ruler", "Табуляция", [this] {
            if (!edit->isReadOnly())
                paragraph::editTabs(this,edit->textCursor());
            paper->focusEditor();
        }, true);
        auto scripts = row();
        group(layout, "Текст")->addLayout(scripts);
        auto script = [&](QString label, QTextCharFormat::VerticalAlignment value, QString key) {
            auto toggle = button(
                scripts, "type", label,
                [this, value] {
                    QTextCharFormat fmt;
                    fmt.setVerticalAlignment(edit->currentCharFormat().verticalAlignment() == value
                                                 ? QTextCharFormat::AlignNormal
                                                 : value);
                    apply(fmt);
                },
                true);
            shortcut(QKeySequence(key), [toggle] { toggle->click(); });
        };
        script("Верхний индекс", QTextCharFormat::AlignSuperScript, "Ctrl+Shift+=");
        script("Нижний индекс", QTextCharFormat::AlignSubScript, "Ctrl+=");
        auto highlight = button(scripts, "paint-bucket", "Выделить цветом", [] {}, true);
        auto palette = new QMenu(highlight);
        highlight->setMenu(palette);
        highlight->setPopupMode(QToolButton::InstantPopup);
        auto mark = [this](QBrush fill) {
            QTextCharFormat fmt;
            fmt.setBackground(fill);
            apply(fmt);
        };
        palette->addAction("Без цвета", this, [mark] { mark(QBrush(Qt::NoBrush)); });
        const QList<QPair<QString, QString>> shades{
            {"yellow", "Жёлтый"}, {"green", "Зелёный"}, {"cyan", "Бирюзовый"},
            {"magenta", "Пурпурный"}, {"red", "Красный"}, {"blue", "Синий"},
            {"darkBlue", "Тёмно-синий"}, {"darkCyan", "Тёмно-бирюзовый"},
            {"darkGreen", "Тёмно-зелёный"}, {"darkMagenta", "Тёмно-пурпурный"},
            {"darkRed", "Тёмно-красный"}, {"darkYellow", "Тёмно-жёлтый"},
            {"darkGray", "Тёмно-серый"}, {"lightGray", "Светло-серый"},
            {"black", "Чёрный"}, {"white", "Белый"}};
        for (const auto &shade : shades) {
            const auto color = wordHighlights().value(shade.first);
            QPixmap sample(16, 16);
            sample.fill(color);
            palette->addAction(QIcon(sample), shade.second, this, [mark, color] { mark(QBrush(color)); });
        }
        textTools();
        auto review = tab("Рецензирование");
        auto revisions = row();
        group(review, "Исправления")->addLayout(revisions);
        auto proposeEdit = button(revisions, "replace", "Предложить", [this] { reviewDocument(true); }, true);
        proposeEdit->setToolTip("Предложить исправление в тексте (Ctrl+Shift+E)");
        shortcut(QKeySequence("Ctrl+Shift+E"), [this] { reviewDocument(true); });
        auto record = button(revisions, "file-clock", "Записать правки", [this] { recordEdits(); }, true);
        record->setToolTip("Записать несохранённые изменения текста как исправления в копии");
        button(revisions, "file-check-2", "Исправления", [this] { reviewDocument(); }, true);
        auto notes = row();
        group(review, "Примечания")->addLayout(notes);
        auto addNote = button(notes, "plus", "Новое примечание", [this] { comment(); }, true);
        addNote->setToolTip("Новое примечание (Ctrl+Alt+M)");
        shortcut(QKeySequence("Ctrl+Alt+M"), [this] { comment(); });
        button(notes, "letter-text", "Изменить примечание", [this] { comment(false, true); }, true);
        button(notes, "x", "Удалить примечание", [this] { comment(true); }, true);
        button(notes, "chevron-down", "Следующее", [this] { nextComment(); }, true);
        commentsButton = button(notes, "text-quote", "Примечания", [this] {
            showComments();
            paper->focusEditor();
        }, true, true);
        button(group(review, "Текст"), "file-text", "Сноски и колонтитулы", [this] { editStories(); }, true);
        button(group(review, "Подсчёт"), "hash", "Статистика", [this] { showStatistics(); }, true);
        shortcut(QKeySequence("Ctrl+Shift+G"), [this] { showStatistics(); });
        auto view = tab("Вид");
        outlineButton = button(
            group(view, "Переходы"), "list-collapse", "Навигация", [this] {
                outlinePanel->setVisible(outlineButton->isChecked());
                rebuildOutline();
                paper->focusEditor();
            }, true, true);
        auto pages = row();
        group(view, "Отображение")->addLayout(pages);
        auto showRuler = button(pages, "ruler", "Линейка", [this] {
            const bool show = ruler->isHidden();
            QSettings().setValue("view/ruler", show);
            ruler->setVisible(show);
            updateRulers();
            paper->focusEditor();
        }, true, true);
        showRuler->setChecked(QSettings().value("view/ruler", true).toBool());
        verticalButton = button(pages, "ruler", "Вертикальная", [this] {
            QSettings().setValue("view/verticalRuler", verticalButton->isChecked());
            updateRulers();
            paper->focusEditor();
        }, true, true);
        verticalButton->setChecked(QSettings().value("view/verticalRuler", true).toBool());
        verticalButton->setToolTip("Вертикальная линейка для верхнего и нижнего полей в режиме страниц");
        pageMode = button(
            pages, "file-text", "По страницам", [this] { togglePages(pageMode->isChecked()); }, true, true);
        pageMode->setChecked(edit->paginated);
        pageMode->setToolTip("Переключить постраничный и непрерывный вид");
        button(pages, "book-open", "Перейти к странице", [this] { gotoPage(); }, true);
        shortcut(QKeySequence("Ctrl+G"), [this] { gotoPage(); });
        shortcut(QKeySequence("Ctrl+PgUp"), [this] { jumpPage(edit->currentPage() - 1); });
        shortcut(QKeySequence("Ctrl+PgDown"), [this] { jumpPage(edit->currentPage() + 1); });
        button(group(view, "Документ"), "book-open", "Предпросмотр", [this] { preview(); }, true);
        auto fit = row();
        group(view, "Вписать")->addLayout(fit);
        button(fit, "maximize-2", "По ширине", [this] { fitPage(false); }, true);
        button(fit, "file-text", "Одна страница", [this] { fitPage(true); }, true);
        viewGroup(view);
        fileAction("printer", "Предварительный просмотр и печать…", QKeySequence("Ctrl+P"), [this] { preview(); });
        fileAction("file-down", "Экспорт в PDF…", {}, [this] { exportPdf(); });
    }

public:
    Blue() : OfficeWindow("Blue") {
        ruler->openPageSettings = [this] { pageSettings(); };
        vertical->settings = ruler->openPageSettings;
        vertical->guide = [this](double y) {
            edit->guideY = y;
            edit->viewport()->update();
        };
        auto margin = [this](QString side, double mm) {
            if (edit->isReadOnly())
                return;
            auto doc = edit->document();
            auto settings = documentPage(doc);
            auto margins = settings["margins_mm"].toObject();
            for (QString key : {"left", "right", "top", "bottom"})
                margins[key] = margins.value(key).toDouble(20);
            margins[side] = mm;
            if (paperSize(settings).width() - margins["left"].toDouble() - margins["right"].toDouble() < 1)
                return;
            if (paperSize(settings).height() - margins["top"].toDouble() - margins["bottom"].toDouble() < 1)
                return;
            settings["margins_mm"] = margins;
            setDocumentPage(doc, settings);
        };
        vertical->apply = margin;
        ruler->changeMargin = [margin](bool left, double mm) { margin(left ? "left" : "right", mm); };
        tools();
        findTools();
        warning->setStyleSheet("background:#fff4d8; color:#59451c; padding:6px 16px; font-size:13px;");
        warning->setWordWrap(true);
        body->addWidget(warning);
        setupOutline();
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
            rebuildOutline();
            if (commentsButton->isChecked())
                showComments();
            totalStats = statistics(edit->toPlainText());
            updateStatistics();
        });
        updateRulers();
        countWords.start(0);
        detail->setToolTip("Статистика (Ctrl+Shift+G)");
        detail->setCursor(Qt::PointingHandCursor);
        detail->installEventFilter(this);
        selectionTimer.setSingleShot(true);
        connect(edit, &QTextEdit::selectionChanged, this, [this] { selectionTimer.start(80); });
        connect(&selectionTimer, &QTimer::timeout, this, &Blue::updateStatistics);
    }
    friend class BlueTextToolsTest;
    friend class BlueTest;
    friend class LayoutTest;
};

#include "text_tools.h"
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
