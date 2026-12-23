#pragma once

namespace GreenData {
inline Array split(const QString &text,QChar divider,bool quotes,bool trim,bool combine){
    Array columns;
    QString current;
    bool quoted=false;
    auto push=[&] {
        auto field=trim ? current.trimmed() : current;
        columns.append(field.isEmpty()?QJsonValue(QJsonValue::Null):QJsonValue(field));
        current.clear();
    };
    for(int i=0;i<text.size();++i) {
        const auto ch=text[i];
        if(quotes && ch=='"' && (quoted || current.isEmpty())) {
            if(quoted && i+1<text.size() && text[i+1]=='"') {
                current+='"';++i;
            }else quoted=!quoted;
        }else if(!quoted && ch==divider){
            push();
            if(combine) while(i+1<text.size() && text[i+1]==divider)++i;
        }else current+=ch;
    }
    if(quoted)throw QString("В исходном тексте есть незакрытая кавычка.");
    push();
    return columns;
}

inline QString title(int action) {
    return QStringList{"Текст по столбцам","Удаление дубликатов","Транспонирование","Очистка текста"}.at(action);
}
inline QJsonValue clean(QJsonValue v,bool trim,bool compact,bool hard) {
    if(!v.isString()) return v;
    auto s=v.toString();
    if(hard) s.replace(QChar(0xa0),QChar(' '));
    if(trim) s=s.trimmed();
    if(compact) s.replace(QRegularExpression("[ \\t]{2,}")," ");
    return s.isEmpty()?QJsonValue(QJsonValue::Null):QJsonValue(s);
}
}

// The preview and commit use the same in-memory matrix. Never parse an
// imported text fragment as a formula, even when it starts with '='.
void Green::transformData(int op) {
    if (!commitPending() || cells->locked) return;
    auto area=dataArea();
    if(op==0 && selection().width()==1) {
        area.setLeft(selection().left());
        area.setWidth(1);
    }
    if (!area.isValid() || (op==0 && area.width()!=1)) throw QString("Выделите один столбец с текстом.");
    if(op==1 && area.width()>512) throw QString("Для поиска повторов выберите до 512 столбцов.");
    requireFillArea(area);
    const auto source=readBlock(area);
    const auto input=source["values"].toArray();
    const auto styles=source["formatting"].toObject();
    const auto ids=styles["ids"].toArray();
    const auto formulas=source["formulas"].toObject();
    const bool copyOnly=op==2 || !formulas.isEmpty();
    if(input.isEmpty())return;
    if(op==0) for(auto v:input){
        auto cell=v.toArray().first();
        if(!cell.isString()&&!cell.isNull()) throw QString("Выберите текстовый столбец. Числа и даты нельзя разбить на части без смены формата.");
    }
    QDialog d(this);
    d.setObjectName("transformData");
    d.setWindowTitle(GreenData::title(op));
    d.resize(685,op==1?570:445);
    auto layout=new QVBoxLayout(&d);
    layout->setContentsMargins(15,14,15,12);
    layout->setSpacing(10);
    auto head=new QLabel(GreenData::title(op));
    head->setStyleSheet("font-weight:bold;font-size:17px;color:"+accent);
    layout->addWidget(head);
    auto sourceName=address(area.top(),area.left())+":"+address(area.bottom(),area.right());
    auto line=row(nullptr,9);
    layout->addLayout(line);
    line->addWidget(new QLabel("Исходные данные    "+sourceName));
    line->addStretch();
    line->addWidget(new QLabel("Результат с ячейки"));
    auto output=new QLineEdit;
    output->setObjectName("outputLocation");
    output->setMaximumWidth(105);
    output->setText(copyOnly ? (area.bottom()+1+area.width()<Rows ? address(area.bottom()+2,area.left()) : QString())
                             : address(area.top(),area.left()));
    line->addWidget(output);
    auto options=row(nullptr,9);
    layout->addLayout(options);
    auto flag=[&](QString label,bool checked){
        auto b=new QCheckBox(label);
        b->setChecked(checked);
        options->addWidget(b);
        return b;
    };
    QComboBox *delimiter=nullptr;
    QLineEdit *custom=nullptr;
    QCheckBox *first=nullptr,*second=nullptr,*third=nullptr;
    QListWidget *keys=nullptr;
    const QString dividers="\t;, |";
    if(op==0){
        delimiter=new QComboBox;
        delimiter->addItems({"Табуляция","Точка с запятой","Запятая","Пробел","Черта |","Другой"});
        auto sample=input[0].toArray()[0].toString();
        int at=0;
        for(int i=0;i<dividers.size();i++)
            if(sample.count(dividers[i])>sample.count(dividers[at])) at=i;
        delimiter->setCurrentIndex(at);
        options->addWidget(delimiter);
        custom=new QLineEdit;
        custom->setMaximumWidth(42);
        custom->setMaxLength(1);
        options->addWidget(custom);
        first=flag("Кавычки",true);
        second=flag("Обрезать пробелы",true);
        third=flag("Объединять разделители",false);
    }else if(op==1){
        first=flag("Строка заголовков",area.height()>1);
        second=flag("Учитывать регистр",false);
        third=flag("Игнорировать пробелы по краям",true);
        auto choose=row(nullptr,7);
        layout->addLayout(choose);
        choose->addWidget(new QLabel("Сравниваемые столбцы"),1);
        keys=new QListWidget;
        keys->setMaximumHeight(105);
        keys->setObjectName("compareColumns");
        for (int i=0;i<area.width();++i)
            (new QListWidgetItem(keys))->setCheckState(Qt::Checked);
        for(bool all:{true,false}) {
            auto b=new QPushButton(all ? "Выбрать все" : "Снять все");
            b->setAutoDefault(false);
            choose->addWidget(b);
            connect(b,&QPushButton::clicked,&d,[keys,all] {
                {QSignalBlocker g(keys);
                for (int i=0;i<keys->count();++i) keys->item(i)->setCheckState(all?Qt::Checked:Qt::Unchecked);}
                keys->itemChanged(keys->item(0));
            });
        }
        layout->addWidget(keys);
    }else if(op==2) {
        first=flag("Перенести оформление ячеек",!ids.isEmpty());
        first->setEnabled(!ids.isEmpty());
    }else{
        first=flag("Пробелы по краям",true);
        second=flag("Повторные пробелы",true);
        third=flag("Неразрывные пробелы",false);
    }
    options->addStretch();
    auto note=new QLabel(copyOnly ? "Значения будут скопированы в пустую область. Формулы останутся в источнике." :
        op==1 ? "Сохраняется первая запись. При замене исходных данных хвост диапазона будет очищен." :
        op==0 ? "Части строки останутся текстом, включая начальные нули. Занятые соседние ячейки защищены." :
                "Меняется только текст. Числа и даты сохранят исходный формат.");
    note->setWordWrap(true);
    layout->addWidget(note);
    auto preview=new QTableWidget;
    preview->setObjectName("transformPreview");
    preview->setEditTriggers(QAbstractItemView::NoEditTriggers);
    preview->setSelectionMode(QAbstractItemView::NoSelection);
    preview->setAlternatingRowColors(true);
    preview->horizontalHeader()->setMinimumSectionSize(95);
    preview->horizontalHeader()->setSectionResizeMode(QHeaderView::Stretch);
    preview->verticalHeader()->setDefaultSectionSize(26);
    preview->setStyleSheet("QTableWidget{background:white;alternate-background-color:"+tint+
        ";gridline-color:#dbe5e1;border:1px solid #d5dee0;}QHeaderView::section{background:"+accent+";color:white;padding:4px;border:none;}");
    layout->addWidget(preview,1);
    auto message=new QLabel;
    message->setWordWrap(true);
    layout->addWidget(message);
    auto buttons=new QDialogButtonBox(QDialogButtonBox::Apply|QDialogButtonBox::Cancel);
    auto accept=buttons->button(QDialogButtonBox::Apply);
    accept->setText("Применить");
    accept->setDefault(true);
    layout->addWidget(buttons);
    connect(accept,&QPushButton::clicked,&d,&QDialog::accept);
    connect(buttons,&QDialogButtonBox::rejected,&d,&QDialog::reject);
    Array result,resultIds;
    QRect target;
    QObject scope;
    auto refresh=[&] {
        accept->setEnabled(false);
        result=Array();
        resultIds=Array();
        preview->setRowCount(0);
        message->setStyleSheet("color:#a53635;");
        try{
            const auto pt=position(output->text().trimmed().toUpper());
            if(pt.x()<0) throw QString("Укажите допустимый адрес ячейки.");
            int width=area.width();
            int removed=0;
            if(op==0){
                bool own=delimiter->currentIndex()==dividers.size();
                custom->setVisible(own);
                if(own&&custom->text().isEmpty())throw QString("Введите разделитель.");
                QChar mark=own?custom->text().at(0):dividers.at(delimiter->currentIndex());
                width=0;
                for(auto row:input){
                    auto values=GreenData::split(row.toArray().at(0).toString(),mark,first->isChecked(),second->isChecked(),third->isChecked());
                    width=qMax(width,values.size());
                    if(qint64(width)*input.size()>100000) throw QString("После разделения получится более 100 000 ячеек.");
                    result.append(values);
                }
                if(width<2)throw QString("Разделитель не найден. Выберите другой.");
                for(int r=0;r<result.size();++r) {
                    auto row=result.at(r).toArray();
                    while(row.size()<width)row.append(QJsonValue::Null);
                    result.replace(r,row);
                }
            }else if(op==1){
                QVector<int> fields;
                QSignalBlocker guard(keys);
                for(int k=0;k<width;++k){
                    auto name=columnName(area.left()+k);
                    if(first->isChecked())name+="    "+input.first().toArray().at(k).toVariant().toString().left(80);
                    keys->item(k)->setText(name);
                    if(keys->item(k)->checkState()==Qt::Checked)fields<<k;
                }
                if(fields.isEmpty())throw QString("Выберите столбцы для сравнения.");
                QSet<QByteArray> seen;
                for(int r=0;r<input.size();++r){
                    Array identity;
                    auto row=input.at(r).toArray();
                    if(r!=0||!first->isChecked()){
                        for(int k:fields){
                            auto v=row.at(k);
                            if(v.isString()){
                                auto s=v.toString();
                                if(third->isChecked())s=s.trimmed();
                                if(!second->isChecked())s=s.toCaseFolded();
                                v=s;
                            }
                            identity.append(v);
                        }
                        auto key=QJsonDocument(identity).toJson(QJsonDocument::Compact);
                        if(seen.contains(key)){++removed;continue;}
                        seen.insert(key);
                    }
                    result.append(row);
                    if(!ids.isEmpty())resultIds.append(ids.at(r));
                }
            }else if(op==2){
                width=input.size();
                for(int c=0;c<area.width();++c) {
                    Array row,fmt;
                    for(int r=0;r<input.size();++r) {
                        row.append(input.at(r).toArray().at(c));
                        if(first->isChecked())fmt.append(ids.at(r).toArray().at(c));
                    }
                    result.append(row);
                    if(first->isChecked())resultIds.append(fmt);
                }
            }else{
                for(auto row:input) {
                    Array next;
                    for(auto v:row.toArray())
                        next.append(GreenData::clean(v,first->isChecked(),second->isChecked(),third->isChecked()));
                    result.append(next);
                }
                resultIds=ids;
            }
            if(pt.x()>Columns-width||pt.y()>Rows-result.size())throw QString("Результат выходит за границы листа.");
            target=QRect(pt,QSize(width,result.size()));
            if((copyOnly||pt!=area.topLeft()) && target.intersects(area))
                throw QString("Укажите свободную область за пределами исходных данных.");
            preview->setColumnCount(qMin(width,8));
            preview->setRowCount(qMin(8,result.size()));
            for(int c=0;c<preview->columnCount();++c)
                preview->setHorizontalHeaderItem(c,new QTableWidgetItem(columnName(pt.x()+c)));
            for(int r=0;r<preview->rowCount();++r){
                preview->setVerticalHeaderItem(r,new QTableWidgetItem(QString::number(pt.y()+r+1)));
                for(int c=0;c<preview->columnCount();++c)
                    preview->setItem(r,c,new QTableWidgetItem(result.at(r).toArray().at(c).toVariant().toString().left(200)));
            }
            QString stats=QString("Результат   %1:%2      Строк  %3      Столбцов  %4")
                    .arg(address(pt.y(),pt.x()),address(target.bottom(),target.right())).arg(result.size()).arg(width);
            if(op==1)stats+=QString("      Повторов  %1").arg(removed);
            message->setStyleSheet("color:"+accent);
            message->setText(stats);
            accept->setEnabled(op!=1||removed>0||pt!=area.topLeft());
        }catch(const QString &why){ message->setText(why); }
    };
    for(auto option:{first,second,third})if(option)connect(option,&QCheckBox::toggled,&scope,refresh);
    if(keys)connect(keys,&QListWidget::itemChanged,&scope,refresh);
    if(delimiter)connect(delimiter,QOverload<int>::of(&QComboBox::currentIndexChanged),&scope,refresh);
    if(custom)connect(custom,&QLineEdit::textChanged,&scope,refresh);
    connect(output,&QLineEdit::textChanged,&scope,refresh);
    refresh();
    for(;;) {
        if(d.exec()!=QDialog::Accepted || !accept->isEnabled())return;
        requireFillArea(target);
        auto dest=readBlock(target);
        auto occupied=dest["values"].toArray();
        auto expressions=dest["formulas"].toObject();
        bool blocked=false;
        for(int y=0;y<target.height()&&!blocked;++y) {
            for(int x=0;x<target.width();++x) {
                int r=target.top()+y,c=target.left()+x;
                if(area.contains(c,r))continue;
                if(!occupied.at(y).toArray().at(x).isNull()||expressions.contains(address(r,c))){
                    message->setStyleSheet("color:#a53635;");
                    message->setText("Ячейка "+address(r,c)+" занята. Измените адрес результата.");
                    blocked=true;
                    break;
                }
            }
        }
        if(!blocked)break;
        output->selectAll();output->setFocus();
    }
    if(op==1&&target.topLeft()==area.topLeft()) {
        Array empty;
        for(int i=0;i<area.width();++i)empty.append(QJsonValue::Null);
        while(result.size()<area.height()){
            if(!ids.isEmpty())resultIds.append(ids.at(result.size()));
            result.append(empty);
        }
    }
    Obj clip{{"values",result}};
    if(!resultIds.isEmpty()) {
        auto fmt=styles;
        fmt["ids"]=resultIds;
        clip["formatting"]=fmt;
    }
    change({{"op","paste_range"},{"sheet",cells->sheet.name},{"at",address(target.top(),target.left())},
            {"mode",resultIds.isEmpty()?"values":"source"},{"content",clip}});
    location->setText(address(target.top(),target.left())+":"+address(target.bottom(),target.right()));
    goTo();
}

void Green::specialCells() {
    if(!commitPending())return;
    auto area=dataArea();
    if(!area.isValid()||qint64(area.width())*area.height()>100000)
        throw QString("Выберите до 100 000 ячеек для поиска.");
    QStringList names{"Пустые ячейки","Формулы","Числа","Текст","Логические значения","Ошибки","Константы","Только видимые ячейки"};
    bool ok=false;
    auto choice=QInputDialog::getItem(this,"Выделить группу ячеек","Тип ячеек",names,0,false,&ok);
    if(!ok)return;
    const int kind=names.indexOf(choice);
    Array block;
    worker.run([&](Engine &e){
        block=e.request({{"op","range"},{"sheet",cells->sheet.name},{"at",address(area.top(),area.left())},
                         {"rows",area.height()},{"columns",area.width()}}).toArray();
    });
    QItemSelection ranges;
    int total=0;
    for(int r=0;r<area.height();++r) {
        int begin=-1;
        for(int col=0;col<=area.width();++col){
            bool match=false;
            if(col<area.width()){
                auto entry=block.at(r).toArray().at(col).toObject();
                auto value=entry.value("value");
                bool formula=entry.value("formula").isString();
                switch(kind){
                case 0:match=value.isNull()&&!formula;break;
                case 1:match=formula;break;
                case 2:match=value.isDouble()&&!formula;break;
                case 3:match=value.isString()&&!formula;break;
                case 4:match=value.isBool()&&!formula;break;
                case 5:match=value.isObject();break;
                case 6:match=!formula&&!value.isNull();break;
                case 7:match=!grid->isRowHidden(area.top()+r)&&!grid->isColumnHidden(area.left()+col);break;
                }
            }
            if(match&&begin<0)begin=col;
            if(!match&&begin>=0) {
                auto from=cells->index(area.top()+r,area.left()+begin);
                auto to=cells->index(area.top()+r,area.left()+col-1);
                if(!ranges.isEmpty() && ranges.last().left()==from.column() && ranges.last().right()==to.column() &&
                   ranges.last().bottom()==from.row()-1)
                    ranges.last()=QItemSelectionRange(ranges.last().topLeft(),to);
                else ranges.select(from,to);
                if(ranges.size()>4096)throw QString("Слишком много отдельных групп. Уменьшите диапазон.");
                total+=col-begin; begin=-1;
            }
        }
    }
    if(ranges.isEmpty()){message("Подходящих ячеек нет");return;}
    auto idx=ranges.first().topLeft();
    grid->selectionModel()->setCurrentIndex(idx,QItemSelectionModel::NoUpdate);
    grid->selectionModel()->select(ranges,QItemSelectionModel::ClearAndSelect);
    grid->scrollTo(idx);
    grid->setFocus();
    message(QString("Выделено ячеек — %1").arg(total));
}

void Green::dataTools(QHBoxLayout *data) {
    auto line=row();
    group(data,"Работа с данными")->addLayout(line);
    auto first=column(), second=column();
    line->addLayout(first);
    line->addLayout(second);
    auto transform=[&](QString icon,QString label,int op) {
        auto tool=button(op<2 ? first : second,icon,label,[this,op]{transformData(op);},true);
        tool->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
        tool->setIconSize(QSize(18,18));
        tool->setFixedHeight(29);
        insertTools<<tool;
    };
    transform("columns-3","Текст по столбцам",0);
    transform("list-collapse","Удалить дубликаты",1);
    transform("table-2","Транспонировать",2);
    transform("eraser","Очистить пробелы",3);
    button(group(data,"Поиск"),"text-select","Группы ячеек",[this]{specialCells();},true)->setToolTip("Выделить группу ячеек (Ctrl+Shift+G)");
    shortcut(QKeySequence("Ctrl+Shift+G"),[this]{specialCells();});
}
