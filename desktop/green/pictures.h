#pragma once
#include "grid.h"
#include "office.h"

// Render in viewport coordinates, including frozen panes. DrawingML sizes
// are logical pixels at 96 dpi and independent of the worksheet view zoom.
class PictureLayer : public QObject {
    OfficeWindow *window;
    Grid *grid;
    Cells *cells;
    int selected = -1;
    bool grabbed = false, sizing = false, moved = false;
    QPoint start;
    QRect before, preview;
    double zoom() const { return cells->zoom / 100.; }
    const QVector<SheetImage> &items() const { return cells->sheet.pictures; }
    SheetImage current() const { return items().value(selected); }
    QPoint origin(const SheetImage &image) const;
    QRect bounds(const SheetImage &image) const;
    int hit(QPoint point) const;
    void select(int i);
    void update(Obj command);
    void resizeOrMove(const QRect &box);
    void replace(const QImage &image, bool rotate = false);
    bool eventFilter(QObject *, QEvent *) override;

public:
    PictureLayer(OfficeWindow *window, Grid *grid, Cells *cells);
    std::function<Obj(Obj)> apply;
    std::function<bool()> canUse;
    std::function<void(bool, bool)> activeChanged;
    bool selectedImage() const { return selected >= 0 && selected < items().size(); }
    void reset() { select(-1); }
    void insert(QImage image);
    void insertFile();
    void paste();
    void copy(bool cut);
    void remove();
    void properties();
    void rotate(int angle = -90);
    QSize pictureSize() const;
    void setPictureSize(QSize size);
    void originalSize() { setPictureSize(current().image.size()); }
    void replaceFile();
    void copyCells();
    void contextMenu(QPoint pos);
    int imageAt(QPoint pos) const { return hit(pos); }
    void paint(QPainter &painter);
    void choose();
};
