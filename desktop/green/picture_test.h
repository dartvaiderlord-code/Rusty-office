#pragma once
class GreenPictureTest {
public:
    static void run(Green &win, const QTemporaryDir &tmp) {
        REQUIRE(win.openFile({}));
        auto grid=win.grid;
        auto model=win.cells;
        auto layer=win.pictures;
        auto viewport=grid->viewport();
        const auto file=tmp.filePath("Рисунки на листе.xlsx");
        REQUIRE(win.write(0,0,Array{Array{"Отдел", "План", "Итог"}, Array{"Розница", 450, 470},
                                      Array{"Опт", 320, 365}, Array{"Итого", 770, 835}}));
        win.layoutCommand({{"action","table_style"},{"range","A1:C4"},{"header",true},{"bands",true},
                           {"accent","125E4A"},{"stripe","D9F0E7"}});
        win.location->setText("A1:C4");
        win.goTo();
        layer->copyCells();
        const auto image=QApplication::clipboard()->image();
        REQUIRE(!image.isNull() && image.width()>250 && image.height()>80);
        REQUIRE(image.pixelColor(4,4).green()>image.pixelColor(4,4).red());
        win.location->setText("E3");
        win.goTo();
        grid->setFocus();
        QTest::keyClick(grid, Qt::Key_V, Qt::ControlModifier);
        REQUIRE(model->sheet.pictures.size()==1 && layer->selectedImage());
        REQUIRE(model->sheet.pictures[0].data["at"]=="E3");
        REQUIRE(model->sheet.pictures[0].image.size()==image.size());
        REQUIRE(win.ribbonTabs()->tabText(win.ribbonTabs()->currentIndex())=="Формат рисунка");
        auto corner=grid->visualRect(model->index(2,4)).topLeft();
        REQUIRE(layer->imageAt(corner+QPoint(10,10))==0);
        auto drag=[&](QPoint p,QPoint delta) {
            QTest::mousePress(viewport,Qt::LeftButton,Qt::NoModifier,p);
            auto dest=p+delta;
            QMouseEvent move(QEvent::MouseMove,dest,viewport->mapToGlobal(dest),Qt::NoButton,Qt::LeftButton,Qt::NoModifier);
            QApplication::sendEvent(viewport,&move);
            QTest::mouseRelease(viewport,Qt::LeftButton,Qt::NoModifier,dest);
        };
        drag(corner+QPoint(25,20),QPoint(20,40));
        auto data=model->sheet.pictures[0].data;
        REQUIRE(data["at"]=="E4" && data["offset_x"]==20 && data["offset_y"]==13);
        corner+=QPoint(20,40);
        drag(QRect(corner,image.size()).bottomRight(),QPoint(30,10));
        REQUIRE(model->sheet.pictures[0].data["width_px"]==image.width()+30);
        REQUIRE(model->sheet.pictures[0].data["height_px"]==image.height()+10);
        QTest::qWait(55);
        REQUIRE(win.grab().save("green-picture.png"));
        auto width=win.findChild<QSpinBox *>("pictureWidth");
        auto height=win.findChild<QSpinBox *>("pictureHeight");
        REQUIRE(width && height && width->value()==image.width()+30);
        width->setValue(2*(image.width()+30));
        REQUIRE(height->value()==2*(image.height()+10));
        QTest::keyClick(width,Qt::Key_Return);
        REQUIRE(model->sheet.pictures[0].data["width_px"]==2*(image.width()+30));
        layer->originalSize();
        REQUIRE(layer->pictureSize()==image.size());
        QTest::keyClick(grid,Qt::Key_C,Qt::ControlModifier);
        REQUIRE(QApplication::clipboard()->image().size()==image.size());
        layer->rotate();
        REQUIRE(model->sheet.pictures[0].image.size()==image.size().transposed());
        win.history(false);
        REQUIRE(model->sheet.pictures[0].image.size()==image.size());
        REQUIRE(win.write(9,0,Array{Array{42}}));
        REQUIRE(win.saveFile(file));
        REQUIRE(win.openFile(file));
        REQUIRE(model->sheet.pictures.size()==1);
        REQUIRE(model->sheet.pictures[0].data["at"]=="E4");
        REQUIRE(model->cell(9,0)["value"].toDouble()==42);
        QTest::mouseClick(viewport,Qt::LeftButton,Qt::NoModifier,corner+QPoint(21,23));
        REQUIRE(layer->selectedImage());
        QTest::keyClick(grid,Qt::Key_Delete);
        REQUIRE(model->sheet.pictures.isEmpty());
        REQUIRE(model->cell(0,0)["value"]=="Отдел");
        win.history(false);
        REQUIRE(model->sheet.pictures.size()==1);
        REQUIRE(win.saveFile(file));
        REQUIRE(win.openFile({}));
        qInfo()<<"Range snapshot, clipboard image, drag, resize, rotate, undo, delete and XLSX round trip OK";
    }
};
