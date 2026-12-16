#include "theme.h"
#include "quickview.h"
namespace Red {
namespace {
QString columnName(int col) {
    QString value;
    for (int n = col + 1; n; n = (n - 1) / 26)
        value.prepend(QChar('A' + (n - 1) % 26));
    return value;
}
} // namespace
class QuickView::Cells : public QAbstractTableModel {
public:
    const Table *sheet = nullptr;
    int zoom = 100;
    explicit Cells(QObject *parent) : QAbstractTableModel(parent) {}
    void reset(const Table *next) {
        beginResetModel();
        sheet = next;
        endResetModel();
    }
    int rowCount(const QModelIndex &parent = {}) const override {
        return parent.isValid() || !sheet ? 0 : qMax(35, sheet->rows);
    }
    int columnCount(const QModelIndex &parent = {}) const override {
        return parent.isValid() || !sheet ? 0 : qMax(12, sheet->columns);
    }
    QVariant headerData(int section, Qt::Orientation orientation, int role) const override {
        if (role != Qt::DisplayRole)
            return {};
        return orientation == Qt::Vertical ? QString::number(section + 1) : columnName(section);
    }
    QVariant data(const QModelIndex &idx, int role) const override {
        if (!sheet || !idx.isValid())
            return {};
        auto cell = sheet->values.value(Table::key(idx.row(), idx.column()));
        const auto style = sheet->styles.value(cell.style);
        if (role == Qt::BackgroundRole && style.fill.size() == 6)
            return QColor("#" + style.fill);
        if (role == Qt::ForegroundRole) {
            if (darkMode() && style.fill.size() != 6 && QColor("#" + style.ink).lightness() < 90)
                return QColor("#e4e9f1");
            if (style.ink.size() == 6)
                return QColor("#" + style.ink);
            if (style.fill.size() == 6)
                return QColor("#" + style.fill).lightness() > 135 ? QColor("#202735") : QColor("#ffffff");
        }
        if (role == Qt::FontRole) {
            QFont f("Liberation Sans");
            f.setBold(style.bold);
            f.setItalic(style.italic);
            f.setUnderline(style.underline);
            f.setPixelSize(qMax(6, zoom * 15 / 100));
            return f;
        }
        if (role != Qt::DisplayRole && role != Qt::ToolTipRole && role != Qt::TextAlignmentRole)
            return {};
        auto text = cell.text;
        if (role == Qt::TextAlignmentRole) {
            if (style.alignment == "center")
                return int(Qt::AlignCenter);
            if (style.alignment == "right")
                return int(Qt::AlignRight | Qt::AlignVCenter);
            if (style.alignment == "left")
                return int(Qt::AlignLeft | Qt::AlignVCenter);
            bool number = false;
            text.replace(',', '.').toDouble(&number);
            return int(Qt::AlignVCenter | (number ? Qt::AlignRight : Qt::AlignLeft));
        }
        return role == Qt::ToolTipRole ? text.toHtmlEscaped() : text;
    }
};

QuickView::QuickView() {
    cells = new Cells(this);
    auto body = new QVBoxLayout(this);
    body->setContentsMargins(0, 0, 0, 0);
    body->setSpacing(0);
    grid = new QTableView;
    grid->setModel(cells);
    grid->setObjectName("grid");
    grid->setEditTriggers(QAbstractItemView::NoEditTriggers);
    grid->setSelectionMode(QAbstractItemView::ContiguousSelection);
    grid->setAlternatingRowColors(true);
    grid->setHorizontalScrollMode(QAbstractItemView::ScrollPerPixel);
    grid->setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
    grid->setWordWrap(false);
    grid->verticalHeader()->setMinimumSectionSize(8);
    grid->horizontalHeader()->setMinimumSectionSize(25);
    body->addWidget(grid, 1);
    tabs = new QTabBar;
    tabs->setObjectName("sheets");
    tabs->setExpanding(false);
    tabs->setUsesScrollButtons(true);
    tabs->setShape(QTabBar::RoundedSouth);
    connect(tabs, &QTabBar::currentChanged, this, &QuickView::changeSheet);
    body->addWidget(tabs);
    plain = new QPlainTextEdit;
    plain->setReadOnly(true);
    plain->setUndoRedoEnabled(false);
    plain->setFrameShape(QFrame::NoFrame);
    plain->setAcceptDrops(false);
    plain->document()->setDocumentMargin(30);
    body->addWidget(plain, 1);
    for (auto view : {static_cast<QAbstractScrollArea *>(grid), static_cast<QAbstractScrollArea *>(plain)}) {
        view->installEventFilter(this);
        view->viewport()->installEventFilter(this);
    }
}
void QuickView::bind(PreviewPtr preview, int initialZoom) {
    cells->reset(nullptr);
    data = preview;
    hits.clear();
    needle.clear();
    match = -1;
    emit searchStatus({});
    QSignalBlocker blocker(tabs);
    while (tabs->count())
        tabs->removeTab(0);
    plain->clear();
    if (!data)
        return;
    const bool table = !data->sheets.isEmpty();
    grid->setVisible(table);
    tabs->setVisible(table);
    plain->setVisible(!table);
    setFocusProxy(table ? static_cast<QWidget *>(grid) : static_cast<QWidget *>(plain));
    if (table) {
        for (const auto &sheet : qAsConst(data->sheets))
            tabs->addTab(QString(sheet.name).replace("&", "&&"));
        changeSheet(0);
    } else {
        plain->setPlainText(data->text);
        plain->moveCursor(QTextCursor::Start);
    }
    setZoom(initialZoom);
}
void QuickView::changeSheet(int index) {
    if (!data || index < 0 || index >= data->sheets.size())
        return;
    if (cells->sheet)
        for (auto col : cells->sheet->widths.keys())
            grid->horizontalHeader()->resizeSection(col, grid->horizontalHeader()->defaultSectionSize());
    cells->reset(&data->sheets.at(index));
    setZoom(zoom);
    grid->scrollToTop();
    grid->horizontalScrollBar()->setValue(0);
    grid->setFocus();
}
void QuickView::setZoom(int value) {
    zoom = value <= 0 ? 100 : qBound(15, value, 400);
    cells->zoom = zoom;
    if (cells->sheet) {
        grid->horizontalHeader()->setDefaultSectionSize(qMax(25, 118 * zoom / 100));
        grid->verticalHeader()->setDefaultSectionSize(qMax(10, 30 * zoom / 100));
        const auto &widths = cells->sheet->widths;
        for (auto it = widths.constBegin(); it != widths.constEnd(); ++it)
            if (it.key() < cells->columnCount())
                grid->setColumnWidth(it.key(), it.value() * zoom / 100);
        grid->viewport()->update();
    } else {
        plain->setStyleSheet(QString("QPlainTextEdit {font-size:%1px;}").arg(qMax(6, 17 * zoom / 100)));
    }
    emit zoomChanged(zoom);
}
void QuickView::zoomBy(int steps) { setZoom(qRound(zoom * qPow(1.15, steps))); }
void QuickView::clearSelection() {
    grid->clearSelection();
    auto cursor = plain->textCursor();
    cursor.clearSelection();
    plain->setTextCursor(cursor);
}
bool QuickView::eventFilter(QObject *obj, QEvent *event) {
    if (event->type() == QEvent::KeyPress && static_cast<QKeyEvent *>(event)->matches(QKeySequence::Copy)) {
        copy();
        return true;
    }
    if (event->type() == QEvent::Wheel) {
        auto wheel = static_cast<QWheelEvent *>(event);
        if (wheel->modifiers() & Qt::ControlModifier) {
            zoomBy(wheel->angleDelta().y() > 0 ? 1 : -1);
            return true;
        }
    }
    if (event->type() == QEvent::MouseButtonPress &&
        static_cast<QMouseEvent *>(event)->button() == Qt::RightButton &&
        (grid->selectionModel()->hasSelection() || plain->textCursor().hasSelection())) {
        copy();
        return true;
    }
    if (event->type() == QEvent::ContextMenu &&
        (grid->selectionModel()->hasSelection() || plain->textCursor().hasSelection()))
        return true;
    return QWidget::eventFilter(obj, event);
}
void QuickView::copy() {
    QString value;
    if (!cells->sheet) {
        auto cursor = plain->textCursor();
        value = cursor.hasSelection() ? cursor.selectedText().replace(QChar::ParagraphSeparator, '\n')
                                      : plain->toPlainText();
    } else {
        const auto ranges = grid->selectionModel()->selection();
        if (ranges.isEmpty()) {
            emit feedback("Выделите ячейку или диапазон");
            return;
        }
        const auto area = ranges.first();
        const auto &sheet = *cells->sheet;
        const int right = qMin(area.right(), sheet.columns - 1), bottom = qMin(area.bottom(), sheet.rows - 1);
        if (qint64(right - area.left() + 1) * (bottom - area.top() + 1) > 1000000) {
            emit feedback("Слишком большой диапазон");
            return;
        }
        for (int r = area.top(); r <= bottom; ++r) {
            if (r > area.top())
                value += '\n';
            for (int c = area.left(); c <= right; ++c) {
                if (c > area.left())
                    value += '\t';
                value += sheet.at(r, c);
                if (value.size() > 32 << 20) {
                    emit feedback("Слишком большой диапазон");
                    return;
                }
            }
        }
    }
    if (value.trimmed().isEmpty()) {
        emit feedback("Нет текста для копирования");
        return;
    }
    QApplication::clipboard()->setText(value);
    if (QApplication::clipboard()->text() == value)
        emit copied();
    else
        emit feedback("Не удалось скопировать текст");
}
void QuickView::goTo() {
    if (!data)
        return;
    const int count = cells->sheet ? cells->rowCount() : plain->blockCount();
    bool ok;
    int n = QInputDialog::getInt(this, "Перейти к строке", "Номер строки", 1, 1, count, 1, &ok);
    if (!ok)
        return;
    if (cells->sheet)
        grid->setCurrentIndex(cells->index(n - 1, 0));
    else
        plain->setTextCursor(QTextCursor(plain->document()->findBlockByNumber(n - 1)));
}

void QuickView::find(const QString &text, int direction) {
    if (!data)
        return;
    if (needle != text) {
        needle = text;
        hits.clear();
        match = -1;
        if (!needle.isEmpty() && cells->sheet) {
            for (int i = 0; i < data->sheets.size() && hits.size() < 10000; ++i) {
                const auto &items = data->sheets.at(i).values;
                for (auto it = items.constBegin(); it != items.constEnd() && hits.size() < 10000; ++it)
                    if (it.value().text.contains(text, Qt::CaseInsensitive))
                        hits.append(Hit{i, it.key()});
            }
        }
    }
    if (text.isEmpty()) {
        emit searchStatus({});
        return;
    }
    if (!cells->sheet) {
        auto flags = direction < 0 ? QTextDocument::FindBackward : QTextDocument::FindFlags();
        if (!plain->find(text, flags)) {
            plain->moveCursor(direction < 0 ? QTextCursor::End : QTextCursor::Start);
            if (!plain->find(text, flags)) {
                emit searchStatus("Нет совпадений");
                return;
            }
        }
        emit searchStatus("Строка " + QString::number(plain->textCursor().blockNumber() + 1));
        return;
    }
    if (hits.isEmpty()) {
        emit searchStatus("Нет совпадений");
        return;
    }
    match =
        match < 0 ? (direction < 0 ? hits.size() - 1 : 0) : (match + direction + hits.size()) % hits.size();
    auto hit = hits.at(match);
    tabs->setCurrentIndex(hit.sheet);
    auto cell = cells->index(int(hit.pos >> 16), int(hit.pos & 65535));
    grid->setCurrentIndex(cell);
    grid->scrollTo(cell, QAbstractItemView::PositionAtCenter);
    emit searchStatus(QString("%1 из %2").arg(match + 1).arg(hits.size()));
}
} // namespace Red
