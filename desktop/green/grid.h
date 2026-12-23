#pragma once
#include "sheet.h"
#include <QtWidgets>

// Formula selection is an overlay. Keep the table's current index (the
// destination) distinct from every reference selected with the mouse.
class Grid : public QTableView {
    struct Reference {
        QRect cells;
        int offset;
        int length;
    };
    QVector<Reference> references;
    QLineEdit *input = nullptr;
    QPoint anchor{-1, -1};
    int start = -1, length = 0;
    bool dragging = false, replacing = false;
    QTimer autoScroll;
    QPoint pointer;
    QRect fillSource, fillTarget;
    QPoint fillPress;
    bool paintingFormat = false, pickingFormat = false;
    int rowsPinned = 0, columnsPinned = 0;
    QWidget *fixedTop = nullptr, *fixedLeft = nullptr;
    QList<QRect> merged;
    int pinnedExtent(QHeaderView *header) const;
    int sectionStart(QHeaderView *header, int index) const;
    void updateHeaders();
    void paintPanes(QPainter &painter);
    void paintBorders(QPainter &painter);
    void paintFilters(QPainter &painter);
    QToolButton *listButton = nullptr;
    void updateValidationList();
    QRect selectionBlock() const;
    QRect viewportBox(const QRect &cells) const;
    QRect handleBox() const;
    void stopFill();

    void refreshReferences();
    void pointAt(QPoint cell);
    void movePointer(QPoint pos);
    void lockReference();
    bool canPick() const { return input && input->text().startsWith('=') && !input->isReadOnly(); }
    void resetPoint() {
        dragging = false;
        start = -1;
        length = 0;
        autoScroll.stop();
    }

protected:
    void scrollContentsBy(int dx, int dy) override;
    void resizeEvent(QResizeEvent *event) override;
    void setSelection(const QRect &rect, QItemSelectionModel::SelectionFlags flags) override;
    void paintEvent(QPaintEvent *event) override;
    void focusOutEvent(QFocusEvent *event) override;
    void keyPressEvent(QKeyEvent *event) override;
    void mousePressEvent(QMouseEvent *event) override;
    void mouseDoubleClickEvent(QMouseEvent *event) override;
    void mouseMoveEvent(QMouseEvent *event) override;
    void mouseReleaseEvent(QMouseEvent *event) override;

public:
    Grid();
    std::function<void(QPainter &)> paintPictures;
    std::function<void(bool)> formatPicked;
    void setFormatPainting(bool active);
    bool formatPainting() const { return paintingFormat; }
    QRect visiblePane(QPoint cell) const {
        auto box = viewport()->rect();
        if (cell.y() >= rowsPinned)
            box.setTop(pinnedExtent(verticalHeader()));
        if (cell.x() >= columnsPinned)
            box.setLeft(pinnedExtent(horizontalHeader()));
        return box;
    }
    bool showValidationList();
    int sectionAt(QHeaderView *header, int point) const;
    void setPanes(const Obj &pane, const QList<QRect> &spans);
    QRect visualRect(const QModelIndex &idx) const override;
    QModelIndex indexAt(const QPoint &point) const override;
    void scrollTo(const QModelIndex &idx, ScrollHint hint = EnsureVisible) override;
    QString origin, shown;
    std::function<void(QString)> startFormula;
    std::function<void(QRect, QRect, bool)> fill;
    std::function<void(bool, int, int, int)> resizeFinished;
    QRect filterArea;
    QSet<int> filteredColumns;
    std::function<void(int)> filterRequested;
    QRect filterButtonRect(int column) const;
    void bind(QLineEdit *editor);
    void updateFormula(bool pending);
    bool editing() const { return state() == EditingState; }
    // Transfer the draft before a bulk edit without committing the active cell separately.
    void transferDraft() {
        if (editing() && startFormula) {
            if (auto editor = qobject_cast<QLineEdit *>(indexWidget(currentIndex()))) {
                const auto text = editor->text();
                closeEditor(editor, QAbstractItemDelegate::RevertModelCache);
                startFormula(text);
            }
        }
    }
    void finish() {
        if (!editing())
            return;
        setFocus();
        // An inactive window does not send FocusOut to the delegate. Finish
        // the pending edit explicitly before saving or running a command.
        if (editing()) {
            QPointer<QWidget> editor = indexWidget(currentIndex());
            if (editor) {
                commitData(editor);
                if (editor && editing())
                    closeEditor(editor, QAbstractItemDelegate::NoHint);
            }
        }
    }
};
