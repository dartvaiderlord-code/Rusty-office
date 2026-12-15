#pragma once
#include "quickdata.h"
#include <QtWidgets>

namespace Red {
class QuickView : public QWidget {
    Q_OBJECT
public:
    QuickView();
    void bind(PreviewPtr preview, int initialZoom);
    void copy();
    void goTo();
    void setZoom(int percent);
    void zoomBy(int steps);
    void find(const QString &text, int direction = 1);
    void clearSelection();
signals:
    void copied();
    void feedback(QString text);
    void zoomChanged(int percent);
    void searchStatus(QString status);

protected:
    bool eventFilter(QObject *, QEvent *) override;

private:
    friend class RedTest;
    class Cells;
    Cells *cells;
    QTableView *grid;
    QPlainTextEdit *plain;
    QTabBar *tabs;
    PreviewPtr data;
    int zoom = 100;
    struct Hit {
        int sheet;
        quint64 pos;
    };
    QVector<Hit> hits;
    int match = -1;
    QString needle;
    void changeSheet(int index);
};
} // namespace Red
