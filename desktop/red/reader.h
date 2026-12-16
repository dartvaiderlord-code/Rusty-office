#pragma once
#include <QtWidgets>
#include "textlayer.h"
#include <memory>
#include <atomic>

namespace Poppler {
class Document;
}
namespace Red {
struct Djvu;
struct Pdf {
    std::shared_ptr<Djvu> djvu;
    std::shared_ptr<Poppler::Document> document;
    QVector<QSizeF> sizes;
    static std::shared_ptr<Pdf> load(const QByteArray &bytes, const QString &path = {});
    static std::shared_ptr<Pdf> loadDjvu(const QString &path);
    QImage renderDjvu(int index, int width) const;
    TextLayer layer(int page) const;
    QImage render(int index, int width) const;
};
using PdfPtr = std::shared_ptr<Pdf>;

class Reader : public QAbstractScrollArea {
    Q_OBJECT
public:
    enum Mode { Manual, Width, Whole };
    explicit Reader(QWidget *parent = nullptr);
    ~Reader() override;
    void showPdf(PdfPtr data);
    void setMode(Mode newMode);
    void zoomBy(int steps);
    void actualSize();
    void setZoom(int value);
    void copy();
    void selectAll();
    bool hasSelection() const;
    void clearSelection();
    void setOcrEnabled(bool enabled);
    bool hasOcrArea() const { return ocr.page >= 0; }
    int currentPage() const { return current; }
    int pageCount() const { return boxes.size(); }
    int percent() const { return qRound(scale * 75); }
    void goTo(int page);
    void find(const QString &text, int direction = 1);
    void copyPage();
    QListView *navigation;
    bool hasImage(int page) const;
signals:
    void pageChanged(int page);
    void zoomChanged(int percent, int mode);
    void searchStatus(QString status);
    void feedback(QString text);
    void ocrStarted();
    void copied();
    void toggleReading();
    void preferences();

protected:
    void paintEvent(QPaintEvent *) override;
    void resizeEvent(QResizeEvent *) override;
    void wheelEvent(QWheelEvent *) override;
    void keyPressEvent(QKeyEvent *) override;
    void mousePressEvent(QMouseEvent *) override;
    void contextMenuEvent(QContextMenuEvent *) override;
    void mouseDoubleClickEvent(QMouseEvent *) override;
    void mouseReleaseEvent(QMouseEvent *) override;
    void mouseMoveEvent(QMouseEvent *) override;
    void scrollContentsBy(int, int) override;

private:
    friend class RedTest;
    class Thumbnails;
    class Numbers;
    Numbers *numbers;
    PdfPtr pdf;
    QThreadPool renderThread;
    QVector<QRect> boxes;
    int current = 0;
    Mode mode = Manual;
    double scale = 4. / 3.;
    bool moving = false, layingOut = false, rendering = false;
    QPoint origin, scroll;
    QCache<int, TextLayer> layers{16 * 1024};
    TextPosition anchor, focus;
    bool selecting = false;
    struct {
        bool enabled = false, drawing = false, copyPending = false;
        int page = -1;
        QPointF start;
        QRectF area; // page coordinates, independent of scrolling and zoom
        QProcess *process = nullptr;
        QFrame *panel = nullptr;
        QLabel *title = nullptr;
        QPlainTextEdit *preview = nullptr;
        QPushButton *copy = nullptr;
    } ocr;
    void resetOcr();
    void extendOcr(QPoint point);
    void recognize();
    void positionOcr();
    void copyOcr();
    void buildOcrPanel();
    Qt::CursorShape cursorAt(QPoint point) const;
    int ocrPageAt(QPoint point) const;
    QTimer autoScroll;
    QPoint pointer;
    TextPosition position(QPoint point, bool requireHit = false) const;
    void extendSelection(QPoint point);
    void putText(const QString &text);
    void paintSelection(QPainter &p, int page);
    void loadText(int page);
    // In KiB, including thumbnails. Pending work is chosen from the current
    // viewport after each completion so fast scrolling never builds a queue.
    QCache<quint64, QImage> images{72 * 1024};
    QSet<quint64> unavailable;
    QTimer repaintLater;
    struct Match {
        int page;
        QRectF points;
    };
    QVector<Match> matches;
    QString needle;
    int match = -1;
    std::shared_ptr<std::atomic_bool> searching;
    void selectMatch(int step);
    void arrange(bool preserve = true);
    int pageAt(int y) const;
    void activate(int page);
    void schedule();
    void renderNext();
    void drawPage(QPainter *p, int page, QRect bounds, bool thumb = false);
    int renderWidth(int page, bool thumb = false) const;
    quint64 key(int page, bool thumb = false) const;
};
} // namespace Red
