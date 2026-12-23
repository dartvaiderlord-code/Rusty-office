#include "office.h"

namespace {
const QStringList sides{"left", "right", "top", "bottom"};
const QStringList labels{"Слева", "Справа", "Сверху", "Снизу"};
const QList<qreal> factors{1., 10., 25.4};

class MarginPreview : public QWidget {
    QRectF page, content;
    qreal pixels = 1;
    int grabSide = -1;
    // A unit, paper or margin change can schedule a repaint after the next
    // input event. Hit testing and dragging must use the current settings.
    void updateGeometryForPaper() {
        pixels=qMin((width()-32)/paper.width(),(height()-32)/paper.height());
        auto size=paper*pixels;
        page=QRectF(QPointF((width()-size.width())/2.,(height()-size.height())/2.),size);
        content=page.adjusted(margins["left"].toDouble()*pixels,margins["top"].toDouble()*pixels,
                             -margins["right"].toDouble()*pixels,-margins["bottom"].toDouble()*pixels);
    }
    int hit(const QPoint &p) {
        updateGeometryForPaper();
        if (!page.adjusted(-7, -7, 7, 7).contains(p)) return -1;
        const qreal distance[] = {p.x()-content.left(), p.x()-content.right(),
                                  p.y()-content.top(), p.y()-content.bottom()};
        for (int i=0; i<4; ++i)
            if (qAbs(distance[i])<=7) return i;
        return -1;
    }
    void drag(const QPoint &p) {
        updateGeometryForPaper();
        const qreal distance[] = {p.x()-page.left(), page.right()-p.x(), p.y()-page.top(), page.bottom()-p.y()};
        auto extent = grabSide < 2 ? paper.width() : paper.height();
        auto max = extent - margins[sides[grabSide ^ 1]].toDouble() - 1;
        if (max >= 0)
            changed(grabSide, qBound(0.,qreal(qRound(distance[grabSide]/pixels)),max));
    }
    void mousePressEvent(QMouseEvent *e) override {
        if (e->button()==Qt::LeftButton) grabSide=hit(e->pos());
    }
    void mouseReleaseEvent(QMouseEvent *e) override {
        if (e->button()==Qt::LeftButton && grabSide>=0) {
            drag(e->pos());
            grabSide=-1;
            update();
        }
    }
    void mouseMoveEvent(QMouseEvent *e) override {
        if (grabSide>=0) drag(e->pos());
        int side=grabSide<0 ? hit(e->pos()) : grabSide;
        setCursor(side<0 ? Qt::ArrowCursor : side<2 ? Qt::SizeHorCursor : Qt::SizeVerCursor);
    }
    void paintEvent(QPaintEvent *) override {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        updateGeometryForPaper();
        p.fillRect(rect(), QColor("#e9edf3"));
        p.fillRect(page.translated(2,3), QColor("#ced6e2"));
        p.fillRect(page, QColor("#f6f8fc"));
        if (!content.isValid()) {
            p.setPen(QColor("#ad3038"));
            p.drawText(page,Qt::AlignCenter,"Нет места");
            return;
        }
        p.fillRect(content,Qt::white);
        p.save();
        p.setClipRect(content);
        if (sheet) {
            p.fillRect(QRectF(content.left(),content.top(),content.width(),15),accent.lighter(155));
            p.setPen(QColor("#cee0db"));
            for (int i=1;i<5;++i) {
                auto x=content.left()+i*content.width()/5.;
                p.drawLine(QPointF(x,content.top()),QPointF(x,content.bottom()));
            }
            for (auto y=content.top()+15;y<content.bottom();y+=13)
                p.drawLine(QPointF(content.left(),y), QPointF(content.right(),y));
        } else {
            p.fillRect(QRectF(content.left()+6,content.top()+9,content.width()*.57,6),accent);
            for (int i=0;content.top()+26+i*7<content.bottom()-6;++i) {
                if (i%7==6) continue;
                auto w=(content.width()-12)*(i%7==5?.64:1.);
                p.fillRect(QRectF(content.left()+6,content.top()+26+i*7,w,2),QColor("#c1cfe0"));
            }
        }
        p.restore();
        p.setPen(QPen(accent,1,Qt::DashLine));
        p.drawRect(content);
        p.setPen(QPen(Qt::white,1.3));
        p.setBrush(accent);
        for (qreal x:{content.left(),content.right()})
            p.drawRoundedRect(QRectF(x-3,content.center().y()-10,6,20),3,3);
        for (qreal y:{content.top(),content.bottom()})
            p.drawRoundedRect(QRectF(content.center().x()-10,y-3,20,6),3,3);
    }
public:
    bool sheet;
    QColor accent;
    Obj margins;
    QSizeF paper;
    std::function<void(int,double)> changed;
    explicit MarginPreview(bool spreadsheet)
        :sheet(spreadsheet),accent(sheet?"#137755":"#2762b3") {
        setMinimumSize(278,300);
        setObjectName("marginPreview");
        setAccessibleName("Перетаскиваемые границы печатной области");
        setMouseTracking(true);
    }
};
}

Obj pageDialog(QWidget *parent, Obj current, bool spreadsheet) {
    QDialog dialog(parent);
    dialog.setWindowTitle("Параметры страницы");
    dialog.setObjectName("pageSettings");
    auto outer = new QVBoxLayout(&dialog);
    auto panel = new QHBoxLayout;
    outer->addLayout(panel);
    panel->setSpacing(22);
    auto form = new QFormLayout;
    panel->addLayout(form);
    form->setVerticalSpacing(10);
    auto paper = new QComboBox;
    for (QString name : {"A4", "A3", "A5", "Letter", "Legal"}) {
        auto size=paperSize({{"paper",name.toLower()}});
        paper->addItem(QString("%1    %2 × %3 мм").arg(name).arg(size.width()).arg(size.height()),name.toLower());
    }
    paper->setObjectName("paperChoice");
    if (!spreadsheet)
        paper->addItem("Свой формат", "custom");
    const auto custom=current["custom_mm"].toObject();
    paper->setCurrentIndex(qMax(0, paper->findData(custom.isEmpty() ? current["paper"].toString() : "custom")));
    form->addRow("Бумага",paper);
    auto sizes = new QWidget;
    auto fields = row(sizes, 5);
    fields->setContentsMargins(0,0,0,0);
    auto edge = [&](QString key, double fallback, QString label) {
        auto box = new QDoubleSpinBox;
        box->setRange(10,558.8);
        box->setValue(custom[key].toDouble(fallback));
        box->setSuffix(" мм");
        box->setToolTip(label);
        box->setAccessibleName(label);
        box->setObjectName("paper_"+key);
        fields->addWidget(box);
        return box;
    };
    auto shortEdge=edge("width",210,"Короткая сторона");
    fields->addWidget(new QLabel("×"));
    auto longEdge=edge("height",297,"Длинная сторона");
    form->addRow(sizes);
    auto orientation = new QComboBox;
    orientation->addItem("Книжная","portrait");
    orientation->addItem("Альбомная","landscape");
    orientation->setCurrentIndex(current["orientation"]=="landscape");
    form->addRow("Ориентация",orientation);
    auto preset = new QComboBox;
    preset->setObjectName("marginPreset");
    preset->addItem("Свои поля");
    auto addPreset=[&](QString label,double lr,double tb) {
        preset->addItem(label,Obj{{"left",lr},{"right",lr},{"top",tb},{"bottom",tb}});
    };
    if (spreadsheet) {
        addPreset("Обычные",17.78,19.05);
        addPreset("Узкие",6.35,19.05);
        addPreset("Широкие",25.4,25.4);
    } else {
        addPreset("Обычные",25.4,25.4);
        addPreset("Узкие",12.7,12.7);
        addPreset("Средние",19.05,25.4);
        addPreset("Широкие",50.8,25.4);
    }
    addPreset("По 2 см",20,20);
    const auto key=spreadsheet ? "print/greenMargins" : "print/blueMargins";
    auto previous=QSettings().value(key).toJsonObject();
    if (previous.size()==4) preset->addItem("Последние применённые",previous);
    form->addRow("Поля",preset);
    auto unit=new QComboBox;
    unit->setObjectName("marginUnit");
    unit->addItems({"Миллиметры","Сантиметры","Дюймы"});
    unit->setCurrentIndex(qBound(0,QSettings().value("print/marginUnit",0).toInt(),2));
    form->addRow("Единицы",unit);
    auto preview=new MarginPreview(spreadsheet);
    auto right=new QVBoxLayout;
    panel->addLayout(right,1);
    right->addWidget(preview,1);
    auto dimensions=new QLabel;
    dimensions->setAlignment(Qt::AlignCenter);
    right->addWidget(dimensions);
    auto help=new QLabel("Перемещайте маркеры на образце");
    help->setAlignment(Qt::AlignCenter);
    right->addWidget(help);
    QVector<QDoubleSpinBox*> boxes;
    for (const auto &side:sides) {
        preview->margins[side]=current["margins_mm"].toObject()[side].toDouble(20);
        auto box=new QDoubleSpinBox;
        box->setObjectName("margin_"+side);
        form->addRow(labels[boxes.size()],box);
        boxes.append(box);
    }
    QString optionKey=spreadsheet?"grid_lines":"page_numbers";
    auto option=new QCheckBox(spreadsheet?"Печатать сетку":"Нумерация страниц");
    option->setChecked(current[optionKey].toBool());
    form->addRow(option);
    auto buttons = new QDialogButtonBox(QDialogButtonBox::Ok|QDialogButtonBox::Cancel);
    buttons->button(QDialogButtonBox::Cancel)->setText("Отмена");
    outer->addWidget(buttons);
    Obj result;
    auto update=[&] {
        const auto m=preview->margins;
        result={{"paper",paper->currentData().toString()},{"orientation",orientation->currentData().toString()},
                {"margins_mm",m},{optionKey,option->isChecked()}};
        bool user=paper->currentData()=="custom";
        sizes->setVisible(user);
        if (user) {
            result.remove("paper");
            result["custom_mm"]=Obj{{"width",shortEdge->value()},{"height",longEdge->value()}};
        }
        preview->paper=paperSize(result);
        preview->update();
        auto w=preview->paper.width()-m["left"].toDouble()-m["right"].toDouble();
        auto h=preview->paper.height()-m["top"].toDouble()-m["bottom"].toDouble();
        bool order=!user || shortEdge->value()<=longEdge->value();
        auto valid=w>=1 && h>=1 && order;
        buttons->button(QDialogButtonBox::Ok)->setEnabled(valid);
        dimensions->setText(valid?QString("Область печати   %1 × %2 мм").arg(w,0,'f',2).arg(h,0,'f',2)
                                 :order ? "Уменьшите поля страницы" : "Сначала укажите короткую сторону");
    };
    auto refresh=[&] {
        int u=unit->currentIndex();
        for (int i=0;i<4;++i) {
            auto box=boxes[i];
            QSignalBlocker block(box);
            box->setDecimals(u==0?2:3);
            box->setRange(0,400/factors[u]);
            box->setSingleStep(u==0?1.:u==1?.1:.05);
            box->setSuffix(QStringList{" мм"," см"," ″"}[u]);
            box->setValue(preview->margins[sides[i]].toDouble()/factors[u]);
        }
        update();
    };
    auto setMargin=[&](int i, double value) {
        preview->margins[sides[i]]=qRound(value*100)/100.;
        preset->setCurrentIndex(0);
        update();
    };
    preview->changed=[&](int i,double value) {setMargin(i,value);refresh();};
    for (int i=0;i<4;++i)
        QObject::connect(boxes[i],qOverload<double>(&QDoubleSpinBox::valueChanged),&dialog,
                         [&,i](double v){setMargin(i,v*factors[unit->currentIndex()]);});
    auto index=qOverload<int>(&QComboBox::currentIndexChanged);
    for (auto box : {shortEdge,longEdge})
        QObject::connect(box,qOverload<double>(&QDoubleSpinBox::valueChanged),&dialog,update);
    QObject::connect(paper,index,&dialog,update);
    QObject::connect(orientation,index,&dialog,update);
    QObject::connect(option,&QCheckBox::toggled,&dialog,update);
    QObject::connect(unit,index,&dialog,refresh);
    QObject::connect(preset,index,&dialog,[&](int i){
        if (i>0) {
            preview->margins=preset->itemData(i).toJsonObject();
            refresh();
        }
    });
    QObject::connect(buttons,&QDialogButtonBox::accepted,&dialog,&QDialog::accept);
    QObject::connect(buttons,&QDialogButtonBox::rejected,&dialog,&QDialog::reject);
    refresh();
    if (dialog.exec()!=QDialog::Accepted || !buttons->button(QDialogButtonBox::Ok)->isEnabled()) return {};
    QSettings().setValue(key,preview->margins);
    QSettings().setValue("print/marginUnit",unit->currentIndex());
    return result;
}
