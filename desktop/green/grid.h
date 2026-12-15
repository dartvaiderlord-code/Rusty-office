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
    void paintEvent(QPaintEvent *event) override;
    void keyPressEvent(QKeyEvent *event) override;
    void mousePressEvent(QMouseEvent *event) override;
    void mouseDoubleClickEvent(QMouseEvent *event) override;
    void mouseMoveEvent(QMouseEvent *event) override;
    void mouseReleaseEvent(QMouseEvent *event) override;

public:
    Grid();
    QString origin, shown;
    std::function<void(QString)> startFormula;
    void bind(QLineEdit *editor);
    void updateFormula(bool pending);
    bool editing() const { return state() == EditingState; }
    void finish() {
        if (editing())
            setFocus();
    }
};
