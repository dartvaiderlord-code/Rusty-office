#pragma once
class GreenDataTest {
public:
    static void run(Green &win,const QTemporaryDir &tmp){
        auto grid=win.grid;
        auto model=win.cells;
        REQUIRE(win.openFile({}));
        auto select=[&](QString range){win.location->setText(range);win.goTo();};
        auto act=[&](int op,QString at, bool conflict=false) {
            int calls=0;
            QTimer tick;
            QObject::connect(&tick,&QTimer::timeout,&win,[&]{
                auto d=qobject_cast<QDialog*>(QApplication::activeModalWidget());
                if(!d||d->objectName()!="transformData")return;
                auto output=d->findChild<QLineEdit*>("outputLocation");
                auto view=d->findChild<QTableWidget*>("transformPreview");
                REQUIRE(output&&view);
                if(conflict&&calls==0) {
                    output->setText("A1");
                    ++calls;
                    d->accept();return;
                }
                tick.stop();
                if(conflict){
                    bool protectedCell=false;
                    for(auto label:d->findChildren<QLabel*>())protectedCell|=label->text().contains("B1 занята");
                    REQUIRE(protectedCell);
                }
                output->setText(at);
                REQUIRE(view->rowCount()>0);
                if(op==0) REQUIRE(d->grab().save("green-split.png"));
                if(op==1) REQUIRE(d->grab().save("green-unique.png"));
                ++calls;
                d->accept();
            });
            tick.start(30);
            win.transformData(op);
            REQUIRE(calls==1+int(conflict));
        };
        REQUIRE(win.write(0,0,Array{Array{"Отдел;Код;План","Сохранить"}, Array{"\"Зал; Запад\";001;90",QJsonValue::Null},
                                    Array{"Центр;=7+1;123",QJsonValue::Null},Array{"Центр;=7+1;123",QJsonValue::Null}}));
        select("A1:A4");
        auto palette=win.findChild<QMenu*>("colors_fill");
        REQUIRE(palette);
        palette->popup(win.mapToGlobal(QPoint(15,15)));
        auto chips=palette->findChildren<QToolButton*>();
        REQUIRE(chips.size()==60);
        chips.first()->click();
        REQUIRE(!palette->isVisible());
        palette->actions().last()->trigger();
        REQUIRE(model->cell(0,0)["value"]=="Отдел;Код;План");
        select("A1:A4");
        act(0,"D1",true);
        REQUIRE(model->cell(0,1)["value"]=="Сохранить");
        REQUIRE(model->cell(1,3)["value"]=="Зал; Запад");
        REQUIRE(model->cell(1,4)["value"]=="001");
        REQUIRE(model->cell(2,4)["value"]=="=7+1"&&!model->cell(2,4)["formula"].isString());
        select("D1:F4");
        act(1,"D1");
        REQUIRE(model->cell(3,3)["value"].isNull());
        REQUIRE(model->cell(2,3)["value"]=="Центр");
        win.history(false);
        REQUIRE(model->cell(3,3)["value"]=="Центр");
        win.history(true);
        select("D1:F3");
        act(2,"A7");
        REQUIRE(model->cell(6,1)["value"]=="Зал; Запад" && model->cell(7,1)["value"]=="001");
        REQUIRE(win.write(11,0,Array{Array{" Москва  и   область ",42,Obj{{"formula","=B12*2"}}}}));
        select("A12:A12");
        act(3,"D12");
        REQUIRE(model->cell(11,3)["value"]=="Москва и область");
        select("A12:E12");
        QTimer::singleShot(30,&win,[]{
            auto dialog=qobject_cast<QInputDialog*>(QApplication::activeModalWidget());
            REQUIRE(dialog);
            dialog->setTextValue("Формулы");
            dialog->accept();
        });
        win.specialCells();
        REQUIRE(grid->selectionModel()->isSelected(model->index(11,2)));
        REQUIRE(!grid->selectionModel()->isSelected(model->index(11,1)));
        auto file=tmp.filePath("Данные.xlsx");
        REQUIRE(win.saveFile(file)&&win.openFile(file));
        REQUIRE(model->cell(7,1)["value"]=="001" && model->cell(11,2)["value"].toDouble()==84);
        REQUIRE(win.openFile({}));
        QApplication::setActiveWindow(&win);
        grid->setFocus();
        QTest::qWait(50);
        qInfo()<<"Text to columns, conflict handling, unique rows, transpose, cleanup and special selection OK";
    }
};
