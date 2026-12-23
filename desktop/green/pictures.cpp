#include "pictures.h"

namespace {
bool allowed(QSize size) {
    return size.width() > 0 && size.height() > 0 && size.width() <= 4096 && size.height() <= 4096 &&
           qint64(size.width()) * size.height() <= 8000000;
}
QImage readImage(QIODevice *input) {
    QImageReader reader(input);
    reader.setAutoTransform(true);
    const auto type = reader.format().toLower();
    if ((type != "png" && type != "jpeg" && type != "jpg") || !allowed(reader.size()))
        throw QString("Выберите PNG или JPEG до 4096 пикселей по стороне и до 8 мегапикселей.");
    auto result = reader.read();
    if (result.isNull() || !allowed(result.size()))
        throw QString("Не удалось прочитать изображение.");
    result.setDevicePixelRatio(1);
    return result;
}
QImage loadPicture(QWidget *parent) {
    auto path = QFileDialog::getOpenFileName(parent, "Рисунок", {}, "Изображения (*.jpg *.jpeg *.png *.JPG *.JPEG *.PNG)");
    if (path.isEmpty())
        return {};
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly) || file.size() > 32 << 20)
        throw QString("Не удалось открыть файл или его размер превышает 32 МиБ.");
    return readImage(&file);
}
QString encode(QImage image) {
    if (!allowed(image.size()))
        throw QString("Максимум 4096 пикселей по стороне и 8 мегапикселей.");
    QByteArray bytes;
    QBuffer buffer(&bytes);
    buffer.open(QIODevice::WriteOnly);
    if (!image.save(&buffer, "PNG") || bytes.size() > 8 << 20)
        throw QString("Не удалось поместить рисунок в книгу. Максимальный размер PNG составляет 8 МиБ.");
    return QString::fromLatin1(bytes.toBase64());
}
Obj placement(const SheetImage &pic) {
    Obj output{{"action", "update"}};
    for (auto k : {"id", "at", "width_px", "height_px", "offset_x", "offset_y"})
        output[k] = pic.data[k];
    return output;
}
}

void Sheet::readPictures(Engine &engine, const Package &zip) {
    pictures.clear();
    int skipped = 0;
    qint64 pixels = 0;
    try {
        auto list = engine.request({{"op","sheet_pictures"}, {"sheet",name}}).toArray();
        for (auto item : list) {
            const auto data = item.toObject();
            try {
                auto bytes = zip.part(data["part"].toString(), 8 << 20);
                QBuffer input(&bytes);
                input.open(QIODevice::ReadOnly);
                auto image = readImage(&input);
                pixels += qint64(image.width()) * image.height();
                if (pixels > 20000000) {
                    skipped++;
                    break;
                }
                pictures.append({data, image});
            } catch (const QString &) { skipped++; }
        }
    } catch (const QString &) { skipped++; }
    // Unsupported objects are retained in the original OOXML package.
    incompletePictures = skipped != 0;
}

PictureLayer::PictureLayer(OfficeWindow *parent, Grid *view, Cells *model)
    : QObject(view), window(parent), grid(view), cells(model) {
    grid->paintPictures = [this](QPainter &p) { paint(p); };
    grid->viewport()->installEventFilter(this);
    grid->installEventFilter(this);
    connect(grid->selectionModel(), &QItemSelectionModel::currentChanged, this, [this] { reset(); });
}
void PictureLayer::select(int index) {
    grabbed = sizing = moved = false;
    if (selected == index && index < 0)
        return;
    selected = index;
    grid->viewport()->unsetCursor();
    grid->viewport()->update();
    if (activeChanged)
        activeChanged(selectedImage(), selectedImage() && !cells->locked && current().data["editable"].toBool());
}
QPoint PictureLayer::origin(const SheetImage &image) const {
    auto at = position(image.data["at"].toString());
    auto box = grid->visualRect(cells->index(at.y(), at.x()));
    return box.topLeft() + QPoint(qRound(image.data["offset_x"].toInt()*zoom()),
                                  qRound(image.data["offset_y"].toInt()*zoom()));
}
QRect PictureLayer::bounds(const SheetImage &image) const {
    const auto &data = image.data;
    const auto at = position(data["at"].toString());
    if (at.x() < 0 || grid->isRowHidden(at.y()) || grid->isColumnHidden(at.x()))
        return {};
    QPoint top = origin(image);
    if (data.contains("to")) {
        const auto end = position(data["to"].toString());
        auto corner = grid->visualRect(cells->index(end.y(),end.x())).topLeft();
        corner += QPoint(qRound(data["to_x"].toInt()*zoom()), qRound(data["to_y"].toInt()*zoom()));
        return QRect(top, corner - QPoint(1,1));
    }
    return QRect(top, QSize(qRound(data["width_px"].toInt()*zoom()),qRound(data["height_px"].toInt()*zoom())));
}
int PictureLayer::hit(QPoint point) const {
    auto contains = [&](const SheetImage &im, int margin) {
        const auto box = bounds(im);
        return box.isValid() && box.adjusted(-margin,-margin,margin,margin).contains(point)
            && grid->visiblePane(position(im.data["at"].toString())).contains(point);
    };
    if (selectedImage() && contains(current(), 5))
        return selected;
    for (int i = items().size()-1; i >= 0; --i)
        if (contains(items()[i], 0))
            return i;
    return -1;
}
void PictureLayer::paint(QPainter &p) {
    if (items().isEmpty())
        return;
    p.save();
    p.setClipping(false);
    p.setRenderHint(QPainter::SmoothPixmapTransform);
    QRect active, clip;
    for (int i=0; i<items().size(); ++i) {
        const auto &im = items()[i];
        auto box = selected == i && moved ? preview : bounds(im);
        if (!box.isValid() || !box.intersects(grid->viewport()->rect()))
            continue;
        auto visible = selected == i && moved ? grid->viewport()->rect()
                                               : grid->visiblePane(position(im.data["at"].toString()));
        if (selected == i) {
            active = box;
            clip = visible;
        }
        p.setClipRect(visible);
        p.drawImage(box,im.image);
    }
    if (active.isValid()) {
        p.setClipRect(clip);
        p.setPen(QPen(QColor("#107354"), 1.5));
        p.setBrush(Qt::NoBrush);
        p.drawRect(active);
        if (current().data["editable"].toBool() && !cells->locked) {
            p.setRenderHint(QPainter::Antialiasing);
            p.setBrush(Qt::white);
            p.drawEllipse(active.bottomRight(), 5, 5);
        }
    }
    p.restore();
}
void PictureLayer::update(Obj command) {
    if (cells->locked)
        throw QString("Редактирование листа запрещено.");
    const auto report = apply({{"op","edit_sheet_picture"},{"sheet",cells->sheet.name},{"picture",command}});
    const auto id = report.value("id");
    if (id.isDouble() && command.value("action") != "delete")
        for (int i=0; i<items().size(); ++i)
            if (items()[i].data["id"] == id) { select(i); break; }
    grid->setFocus();
}
void PictureLayer::insert(QImage image) {
    if (image.isNull())
        throw QString("Не удалось получить рисунок.");
    auto idx=grid->currentIndex();
    if (!idx.isValid())
        return;
    auto size=image.size();
    if (size.width()>580 || size.height()>390)
        size.scale(580,390,Qt::KeepAspectRatio);
    update({{"action","insert"},{"at",address(idx.row(),idx.column())},
            {"width_px",qMax(1,size.width())},{"height_px",qMax(1,size.height())},{"png",encode(image)}});
}
void PictureLayer::insertFile() {
    auto image = loadPicture(window);
    if (!image.isNull())
        insert(image);
}
void PictureLayer::paste() {
    auto clipboard=QApplication::clipboard();
    auto image=clipboard->image();
    if (image.isNull() && clipboard->mimeData()) {
        auto bytes=clipboard->mimeData()->data("image/png");
        QBuffer source(&bytes);
        source.open(QIODevice::ReadOnly);
        image=readImage(&source);
    }
    insert(image);
}
void PictureLayer::copy(bool cut) {
    if (!selectedImage())
        return;
    QApplication::clipboard()->setImage(current().image);
    if (cut)
        remove();
}
void PictureLayer::remove() {
    if (selectedImage())
        update({{"action","delete"},{"id",current().data["id"]}});
}
void PictureLayer::replace(const QImage &image, bool rotateImage) {
    if (image.isNull() || !selectedImage())
        return;
    auto command=placement(current());
    command["png"]=encode(image);
    if (rotateImage) {
        const auto width=command["width_px"].toInt();
        command["width_px"]=command["height_px"];
        command["height_px"]=width;
    }
    update(command);
}
void PictureLayer::replaceFile() {
    if (selectedImage())
        replace(loadPicture(window));
}
void PictureLayer::rotate(int angle) {
    if (selectedImage())
        replace(current().image.transformed(QTransform().rotate(angle)),true);
}

QSize PictureLayer::pictureSize() const {
    const auto pic = current();
    return {pic.data["width_px"].toInt(), pic.data["height_px"].toInt()};
}

void PictureLayer::setPictureSize(QSize size) {
    if (!selectedImage() || size == pictureSize() || size.isEmpty())
        return;
    auto command = placement(current());
    command["width_px"] = size.width();
    command["height_px"] = size.height();
    update(command);
}

void PictureLayer::properties() {
    if (!selectedImage())
        return;
    const auto pic=current();
    QDialog dlg(window);
    dlg.setWindowTitle("Формат рисунка");
    dlg.setObjectName("pictureProperties");
    auto form=new QFormLayout(&dlg);
    auto sample=new QLabel;
    sample->setPixmap(QPixmap::fromImage(pic.image.scaled(260,145,Qt::KeepAspectRatio,Qt::SmoothTransformation)));
    sample->setAlignment(Qt::AlignCenter);
    form->addRow(sample);
    auto location=new QLineEdit(pic.data["at"].toString());
    form->addRow("Верхний левый угол",location);
    auto width=new QSpinBox, height=new QSpinBox;
    for (auto box : {width,height}) {
        box->setRange(1,8192);
        box->setSuffix(" пкс");
    }
    width->setValue(pic.data["width_px"].toInt());
    height->setValue(pic.data["height_px"].toInt());
    form->addRow("Ширина",width);
    form->addRow("Высота",height);
    auto lock=new QCheckBox("Сохранять пропорции");
    lock->setChecked(true);
    form->addRow("",lock);
    const double ratio=double(width->value())/height->value();
    auto link=[&](QSpinBox *a,QSpinBox *b,double coefficient) {
        connect(a,QOverload<int>::of(&QSpinBox::valueChanged),&dlg,[=](int value) {
            if (lock->isChecked()) {
                QSignalBlocker guard(b);
                b->setValue(qRound(value*coefficient));
            }
        });
    };
    link(width,height,1/ratio);
    link(height,width,ratio);
    auto alt=new QLineEdit(pic.data["alt"].toString());
    alt->setMaxLength(1024);
    alt->setMinimumWidth(250);
    form->addRow("Замещающий текст",alt);
    auto buttons=new QDialogButtonBox(QDialogButtonBox::Ok|QDialogButtonBox::Cancel);
    form->addRow(buttons);
    connect(buttons,&QDialogButtonBox::accepted,&dlg,&QDialog::accept);
    connect(buttons,&QDialogButtonBox::rejected,&dlg,&QDialog::reject);
    if (dlg.exec()!=QDialog::Accepted)
        return;
    auto at=position(location->text().trimmed().toUpper());
    if (at.x()<0)
        throw QString("Проверьте адрес ячейки.");
    auto command=placement(pic);
    if (command["at"]!=address(at.y(),at.x())) {
        command["at"]=address(at.y(),at.x());
        command["offset_x"]=0;
        command["offset_y"]=0;
    }
    command["width_px"]=width->value();
    command["height_px"]=height->value();
    command["alt"]=alt->text();
    update(command);
    grid->scrollTo(cells->index(at.y(),at.x()));
}

void PictureLayer::resizeOrMove(const QRect &box) {
    auto command=placement(current());
    if (sizing) {
        command["width_px"]=qBound(1,qRound(box.width()/zoom()),4096);
        command["height_px"]=qBound(1,qRound(box.height()/zoom()),4096);
    } else {
        const auto idx=grid->indexAt(box.topLeft());
        if (!idx.isValid())
            return;
        auto delta=box.topLeft()-grid->visualRect(idx).topLeft();
        command["at"]=address(idx.row(),idx.column());
        command["offset_x"]=qMax(0,qRound(delta.x()/zoom()));
        command["offset_y"]=qMax(0,qRound(delta.y()/zoom()));
    }
    update(command);
}
bool PictureLayer::eventFilter(QObject *watched, QEvent *event) {
    if (!selectedImage() && items().isEmpty())
        return false;
    if (watched==grid && event->type()==QEvent::KeyPress && selectedImage()) {
        auto key=static_cast<QKeyEvent *>(event)->key();
        if (key==Qt::Key_Escape) { reset(); return true; }
        if (key==Qt::Key_Backspace) { window->attempt([this]{ remove(); }); return true; }
        if (key==Qt::Key_Return || key==Qt::Key_F2) {
            if (!cells->locked && current().data["editable"].toBool())
                window->attempt([this]{ properties(); });
            return true;
        }
        if (key!=Qt::Key_Control && key!=Qt::Key_Shift && key!=Qt::Key_Alt)
            reset();
    }
    if (watched!=grid->viewport() || !canUse())
        return false;
    if (event->type()==QEvent::MouseButtonPress || event->type()==QEvent::MouseButtonDblClick) {
        auto mouse=static_cast<QMouseEvent *>(event);
        select(hit(mouse->pos()));
        if (!selectedImage())
            return false;
        grid->setFocus();
        if (cells->locked || !current().data["editable"].toBool() || mouse->button()!=Qt::LeftButton)
            return true;
        if (event->type()==QEvent::MouseButtonDblClick) {
            window->attempt([this]{ properties(); });
            return true;
        }
        start=mouse->pos();
        before=preview=bounds(current());
        grabbed=true;
        sizing=(start-before.bottomRight()).manhattanLength()<=12;
        return true;
    }
    if (event->type()==QEvent::MouseMove && grabbed) {
        auto mouse=static_cast<QMouseEvent *>(event);
        auto d=mouse->pos()-start;
        if (!moved && d.manhattanLength()<QApplication::startDragDistance())
            return true;
        moved=true;
        if (sizing) {
            int w=qBound(8,before.width()+d.x(),qRound(4096*zoom()));
            int h=qBound(8,before.height()+d.y(),qRound(4096*zoom()));
            if (mouse->modifiers() & Qt::ShiftModifier) {
                QSize fit=before.size().scaled(w,h,Qt::KeepAspectRatio);
                w=qMax(1,fit.width());
                h=qMax(1,fit.height());
            }
            preview.setSize({w,h});
        } else {
            auto pos=before.topLeft()+d;
            preview.moveTopLeft(QPoint(qBound(0,pos.x(),qMax(0,grid->viewport()->width()-8)),
                                       qBound(0,pos.y(),qMax(0,grid->viewport()->height()-8))));
        }
        grid->viewport()->update();
        return true;
    }
    if (event->type()==QEvent::MouseButtonRelease && grabbed) {
        grabbed=false;
        if (moved && preview!=before)
            window->attempt([this]{ resizeOrMove(preview); });
        moved=false;
        grid->viewport()->update();
        return true;
    }
    return false;
}
void PictureLayer::contextMenu(QPoint pos) {
    select(hit(pos));
    if (!selectedImage())
        return;
    QMenu menu(window);
    auto add=[&](QString label, Action fn) {
        return menu.addAction(label, this, [this,fn]{ window->attempt(fn); });
    };
    if (!cells->locked && current().data["editable"].toBool()) {
        add("Формат рисунка…",[this]{properties();});
        add("Заменить рисунок…",[this]{replaceFile();});
        add("Повернуть влево",[this]{rotate();});
        add("Повернуть вправо",[this]{rotate(90);});
        add("Отразить по горизонтали",[this]{replace(current().image.mirrored(true,false));});
        add("Отразить по вертикали",[this]{replace(current().image.mirrored(false,true));});
        add("Исходный размер",[this]{originalSize();});
        menu.addSeparator();
    }
    add("Копировать рисунок\tCtrl+C",[this]{copy(false);});
    add("Сохранить как PNG…",[this] {
        auto path=QFileDialog::getSaveFileName(window,"Сохранить рисунок","Рисунок.png","PNG (*.png)");
        if (path.isEmpty()) return;
        if (!path.endsWith(".png",Qt::CaseInsensitive)) path+=".png";
        writeBytes(path,QByteArray::fromBase64(encode(current().image).toLatin1()));
    });
    if (!cells->locked) {
        add("Вырезать\tCtrl+X",[this]{copy(true);});
        add("Удалить рисунок\tDel",[this]{remove();});
    }
    menu.exec(grid->viewport()->mapToGlobal(pos));
}
void PictureLayer::choose() {
    if (items().isEmpty())
        throw QString("На листе пока нет доступных рисунков.");
    QStringList names;
    for (const auto &item:items()) {
        auto label=item.data["alt"].toString();
        if (label.isEmpty()) label=item.data["name"].toString();
        names<<QString("%1.   %2   —   %3").arg(names.size()+1).arg(item.data["at"].toString(),label.left(80));
    }
    bool ok=false;
    auto name=QInputDialog::getItem(window,"Рисунки на листе","Перейти к рисунку",names,0,false,&ok);
    if (!ok) return;
    const int i=names.indexOf(name);
    if (i<0) return;
    auto at=position(items()[i].data["at"].toString());
    auto index=cells->index(at.y(),at.x());
    grid->setCurrentIndex(index);
    grid->scrollTo(index,QAbstractItemView::PositionAtCenter);
    select(i);
    grid->setFocus();
}

void PictureLayer::copyCells() {
    auto selection=grid->selectionModel()->selection();
    if (selection.size()!=1)
        throw QString("Выберите один прямоугольный диапазон.");
    const auto area=selection.first();
    if (qint64(area.width())*area.height()>20000)
        throw QString("Выделите не более 20 000 ячеек для снимка.");
    int w=1,h=1;
    auto width=[&](int c){ return qMax(0,qRound(grid->columnWidth(c)/zoom())); };
    auto height=[&](int r){ return qMax(0,qRound(grid->rowHeight(r)/zoom())); };
    for(int c=area.left(); c<=area.right(); ++c) w+=width(c);
    for(int r=area.top(); r<=area.bottom(); ++r) h+=height(r);
    if (!allowed({w,h}) || w==1 || h==1)
        throw QString("Для снимка выберите меньший диапазон с видимыми ячейками.");
    QImage result(w,h,QImage::Format_RGB32);
    result.fill(Qt::white);
    QPainter painter(&result);
    auto font=grid->font();
    QVector<Borders::Section> rows, columns;
    int y=0;
    for(int r=area.top(); r<=area.bottom(); ++r) {
        const int rowHeight=height(r);
        if (!rowHeight) continue;
        rows.append(Borders::Section{r, y, y + rowHeight});
        int x=0;
        for(int c=area.left(); c<=area.right(); ++c) {
            const int cellWidth=width(c);
            if (!cellWidth) continue;
            if (rows.size() == 1)
                columns.append(Borders::Section{c, x, x + cellWidth});
            if (grid->columnSpan(r,c)>1 || grid->rowSpan(r,c)>1)
                throw QString("Для снимка выберите диапазон без объединений.");
            auto index=cells->index(r,c);
            QRect box(x,y,cellWidth,rowHeight);
            QStyleOptionViewItem option;
            option.initFrom(grid);
            option.state=QStyle::State_Enabled|QStyle::State_Active;
            option.rect=box;
            option.widget=grid;
            option.font=font;
            painter.save();
            painter.setClipRect(box);
            if (cells->zoom==100)
                grid->itemDelegate(index)->paint(&painter,option,index);
            else {
                painter.translate(x,y);
                painter.scale(1./zoom(),1./zoom());
                option.rect=QRect(0,0,grid->columnWidth(c),grid->rowHeight(r));
                grid->itemDelegate(index)->paint(&painter,option,index);
            }
            painter.restore();
            painter.setPen(QColor("#dbe2e8"));
            painter.drawRect(box);
            x+=cellWidth;
        }
        y+=rowHeight;
    }
    Borders::paint(painter, cells->sheet, rows, columns, 1.);
    painter.end();
    QApplication::clipboard()->setImage(result);
}
