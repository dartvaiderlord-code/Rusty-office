#include "office.h"

namespace {
struct KeyInfo {
    QString group, title, keys, keywords;
};
QVector<KeyInfo> commandsFor(bool blue) {
    QVector<KeyInfo> all;
    QString group;
    auto add = [&](QString keys, QString title, QString more = {}) { all.append({group,title,keys,more}); };
    group = "Файлы и окно";
    add("Ctrl+N", "Создать " + QString(blue ? "документ" : "книгу"));
    add("Ctrl+O", "Открыть файл");
    add("Ctrl+S", "Сохранить");
    add("Ctrl+Shift+S  /  F12", "Сохранить как");
    add("Ctrl+P", "Предпросмотр и печать", "принтер pdf");
    add("Ctrl+W", "Закрыть окно");
    add("Alt+Q", "Найти команду", "поиск лента");
    add("Ctrl+F1", "Свернуть или развернуть ленту", "панель");
    add("F11", "Включить или выключить режим фокуса");
    add("Ctrl+колесо", "Изменить масштаб", "мышь увеличить уменьшить");
    add("F1", "Открыть справочник клавиш", "помощь справка");
    group = "Редактирование";
    add("Ctrl+Z", "Отменить действие");
    add("Ctrl+Y  /  Ctrl+Shift+Z", "Повторить действие");
    add("Ctrl+C", "Копировать", "рисунок картинка буфер");
    add("Ctrl+X", "Вырезать", "буфер");
    add("Ctrl+V", "Вставить данные или рисунок", "изображение фото буфер");
    add("Ctrl+Shift+V", blue ? "Вставить только текст" : "Вставить только значения");
    add("Ctrl+F", "Найти", "поиск");
    add("Ctrl+H", "Найти и заменить", "поиск замена");
    add("Ctrl+G", blue ? "Перейти к странице" : "Перейти к адресу или выделить диапазон");
    group = "Оформление";
    add("Ctrl+B", "Полужирный", "жирный bold");
    add("Ctrl+I", "Курсив", "наклонный italic");
    add("Ctrl+U", "Подчёркивание", "underline");
    add("Ctrl+Shift+F", "Выбрать шрифт", "гарнитура");
    add("Ctrl+Shift+C", blue ? "Скопировать формат" : "Формат по образцу", "кисть");
    if (blue) {
        add("Ctrl+Alt+V", "Применить скопированный формат", "кисть");
        add("Ctrl+Space", "Очистить оформление", "пробел");
        add("Ctrl+[  /  Ctrl+]", "Уменьшить или увеличить шрифт", "размер");
        add("Ctrl+Shift+=", "Верхний индекс", "степень");
        add("Ctrl+=", "Нижний индекс");
        add("Shift+F3", "Изменить регистр при закрытом поиске", "прописные строчные");
        add("Ctrl+Alt+0", "Применить обычный стиль");
        add("Ctrl+Alt+1…3", "Назначить уровень заголовка", "стиль");
        group = "Абзацы и таблицы";
        add("Ctrl+L  /  Ctrl+R", "Выровнять по левому или правому краю");
        add("Ctrl+E  /  Ctrl+J", "Выровнять по центру или по ширине");
        add("Ctrl+1  /  Ctrl+5  /  Ctrl+2", "Одинарный, полуторный, двойной интервал");
        add("Ctrl+M  /  Ctrl+Shift+M", "Увеличить или уменьшить отступ");
        add("Ctrl+Shift+8", "Показать непечатаемые символы", "знаки абзаца");
        add("Alt+Shift+↑  /  ↓", "Переместить абзацы вверх или вниз", "стрелки");
        add("Ctrl+Enter", "Вставить разрыв страницы");
        add("Tab  /  Shift+Tab", "Следующая или предыдущая ячейка", "таблица");
        add("Tab", "В конце таблицы добавить строку");
        group = "Вставка и проверка";
        add("Ctrl+K", "Вставить или изменить ссылку", "гиперссылка");
        add("Alt+=", "Вставить уравнение", "формула");
        add("Alt+Shift+D", "Вставить текущую дату");
        add("Alt+Shift+T", "Вставить текущее время");
        add("Ctrl+Shift+Space", "Неразрывный пробел");
        add("Ctrl+Shift+−", "Неразрывный дефис", "минус");
        add("Ctrl+Alt+M", "Добавить примечание", "комментарий");
        add("Ctrl+Shift+E", "Предложить исправление", "рецензирование");
        add("Ctrl+Shift+G", "Статистика текста", "количество слов знаков");
        add("Ctrl+PgUp  /  Ctrl+PgDown", "Предыдущая или следующая страница");
        add("F3  /  Shift+F3", "При поиске перейти вперёд или назад");
    } else {
        add("Ctrl+1", "Открыть настройки границ", "линии формат ячеек");
        add("Ctrl+Shift+&", "Добавить внешние границы", "контур рамка 7");
        add("Ctrl+Shift+_", "Снять границы", "убрать минус");
        add("Ctrl+T", "Форматировать как таблицу", "заголовки заливка полосы");
        group = "Ячейки и листы";
        add("F2", "Изменить ячейку или выбранный рисунок");
        add("Delete", "Очистить содержимое или удалить рисунок", "del");
        add("Ctrl+Space", "Выделить столбец", "пробел");
        add("Shift+Space", "Выделить строку", "пробел");
        add("Ctrl+стрелка", "Перейти к краю блока данных");
        add("Ctrl+Shift+стрелка", "Расширить выделение до края данных");
        add("Ctrl++  /  Ctrl+−", "Вставить или удалить строки и столбцы");
        add("Ctrl+PgUp  /  Ctrl+PgDown", "Предыдущий или следующий лист");
        add("Shift+F11", "Добавить лист");
        add("Ctrl+D  /  Ctrl+R", "Заполнить вниз или вправо", "копировать");
        add("Ctrl + перетаскивание маркера", "Повторить образец без продолжения ряда",
            "заполнение вверх вниз влево вправо копирование");
        add("Esc", "Отменить перетаскивание маркера заполнения", "отмена ряда");
        add("Ctrl+;", "Ввести текущую дату", "точка с запятой");
        add("Ctrl+Shift+;", "Ввести текущее время", "точка с запятой");
        group = "Формулы и данные";
        add("Shift+F3", "Вставить функцию", "мастер поиск формул fx");
        add("Ctrl+Space", "При вводе формулы открыть подсказки", "пробел автодополнение");
        add("Tab", "Подставить выбранное имя функции", "автодополнение");
        add("F4", "Закрепить или изменить ссылку в формуле", "абсолютная относительная доллар");
        add("Ctrl+Enter", "Применить ввод ко всему выделению");
        add("Alt+=", "Автосумма", "sum сложить");
        add("Ctrl+`", "Показать формулы вместо значений");
        add("Ctrl+Shift+L", "Включить или отключить автофильтр");
        add("Ctrl+Alt+L", "Повторно применить фильтр");
        add("Alt+↓", "Открыть фильтр или список значений", "стрелка");
        add("Ctrl+Shift+G", "Выделить группу ячеек", "особые пустые числа формулы");
    }
    return all;
}

QString normalized(QString s) {
    return s.toCaseFolded().replace("ё","е").replace("−","-").replace("пробел","space")
        .replace("контрол","ctrl").replace("шифт","shift").simplified();
}
}

void OfficeWindow::showShortcuts() {
    const auto list = commandsFor(edition == "Blue");
    const auto pref = "keys/favorites/" + edition;
    auto pinned = QSettings().value(pref).toStringList();
    QDialog dialog(this);
    dialog.setObjectName("shortcutGuide");
    dialog.setWindowTitle("Горячие клавиши · " + edition);
    dialog.resize(qMin(840, qMax(640, width()-40)), qMin(570,qMax(400,height()-50)));
    auto body = new QVBoxLayout(&dialog);
    body->setContentsMargins(16,14,16,12);
    body->setSpacing(12);
    auto top = row(nullptr, 12);
    auto heading = new QLabel("Горячие клавиши");
    heading->setStyleSheet("font-size:19px;font-weight:bold;color:" + accent);
    top->addWidget(heading);
    auto query = new QLineEdit;
    query->setObjectName("keyQuery");
    query->setPlaceholderText("Поиск по команде или клавишам");
    query->addAction(glyph("search"), QLineEdit::LeadingPosition);
    query->setClearButtonEnabled(true);
    top->addWidget(query,1);
    body->addLayout(top);
    auto line = row(nullptr,12);
    body->addLayout(line,1);
    auto categories = new QListWidget;
    categories->setObjectName("keySections");
    categories->setFixedWidth(198);
    categories->setStyleSheet("QListWidget{background:transparent;border:none;}QListWidget::item{padding:9px 6px;border-radius:4px;}"
                              "QListWidget::item:selected{color:"+accent+";background:"+tint+";font-weight:bold;}");
    categories->addItems({"Все команды","Избранное"});
    for (const auto &item : list)
        if (categories->findItems(item.group, Qt::MatchExactly).isEmpty())
            categories->addItem(item.group);
    categories->setCurrentRow(0);
    line->addWidget(categories);
    auto table = new QTreeWidget;
    table->setObjectName("keyResults");
    table->setRootIsDecorated(false);
    table->setUniformRowHeights(true);
    table->setColumnCount(2);
    table->setHeaderLabels({"Команда","Клавиши"});
    table->setHorizontalScrollMode(QAbstractItemView::ScrollPerPixel);
    table->header()->setStretchLastSection(false);
    table->header()->setSectionResizeMode(0,QHeaderView::Stretch);
    table->header()->setSectionResizeMode(1,QHeaderView::ResizeToContents);
    table->setStyleSheet("QTreeWidget{border:1px solid #d6dfe8;background:white;border-radius:6px;}"
       "QHeaderView::section{border:0;border-bottom:1px solid #d6dfe8;background:#f7f9fc;padding:8px;color:#51647b;}"
       "QTreeWidget::item{height:33px;padding:0 7px;border-bottom:1px solid #edf1f6;}");
    line->addWidget(table,1);
    auto bottom = row(nullptr,8);
    body->addLayout(bottom);
    auto count = new QLabel;
    bottom->addWidget(count,1);
    auto star = new QPushButton("В избранное");
    star->setObjectName("toggleFavorite");
    auto copy = new QPushButton("Копировать список");
    auto close = new QPushButton("Закрыть");
    for (auto b : {star,copy,close}) { bottom->addWidget(b); b->setAutoDefault(false); }
    close->setDefault(true);
    auto selection = [&] {
        auto item = table->currentItem();
        star->setEnabled(item);
        bool fav = item && pinned.contains(item->data(0,Qt::UserRole).toString());
        star->setText(fav ? "Убрать из избранного" : "В избранное");
    };
    auto refresh = [&] {
        int section = categories->currentRow();
        auto terms = normalized(query->text()).split(' ',Qt::SkipEmptyParts);
        table->clear();
        for (const auto &item : list) {
            if (section == 1 && !pinned.contains(item.title)) continue;
            if (section >= 2 && categories->currentItem()->text() != item.group) continue;
            auto tokens = normalized(item.group+" "+item.title+" "+item.keys+" "+item.keywords);
            if (!std::all_of(terms.cbegin(),terms.cend(),[&](const QString &t){return tokens.contains(t);})) continue;
            bool fav = pinned.contains(item.title);
            auto it = new QTreeWidgetItem(table,{(fav ? "★  " : "")+item.title,item.keys});
            it->setData(0,Qt::UserRole,item.title);
            it->setToolTip(0,item.group + " · " + item.title);
            it->setForeground(1,QColor(accent));
            auto font=it->font(1); font.setBold(true); font.setPixelSize(13); it->setFont(1,font);
        }
        int n=table->topLevelItemCount();
        count->setText(n ? QString("Команд в списке  ·  %1").arg(n) :
                       (section==1 && query->text().isEmpty() ? "Здесь появятся избранные команды" : "Совпадений нет"));
        copy->setEnabled(n);
        table->setCurrentItem(table->topLevelItem(0));
        selection();
    };
    auto toggle = [&] {
        auto current=table->currentItem();
        if (!current) return;
        const auto key=current->data(0,Qt::UserRole).toString();
        int at=table->indexOfTopLevelItem(current);
        if (!pinned.removeAll(key)) pinned.append(key);
        QSettings().setValue(pref,pinned);
        refresh();
        table->setCurrentItem(table->topLevelItem(qMin(at,table->topLevelItemCount()-1)));
    };
    // These callbacks reference dialog-local state. Disconnect them before
    // destruction when the view clears the current selection.
    QObject scope;
    connect(table,&QTreeWidget::currentItemChanged,&scope,selection);
    connect(table,&QTreeWidget::itemDoubleClicked,&scope,toggle);
    connect(star,&QPushButton::clicked,&scope,toggle);
    connect(query,&QLineEdit::textChanged,&scope,refresh);
    connect(categories,&QListWidget::currentRowChanged,&scope,refresh);
    connect(copy,&QPushButton::clicked,&scope,[=] {
        QStringList lines;
        for(int i=0;i<table->topLevelItemCount();++i) {
            auto it=table->topLevelItem(i);
            lines << it->data(0,Qt::UserRole).toString() + "\t" + it->text(1);
        }
        QApplication::clipboard()->setText(lines.join('\n'));
        count->setText("Список скопирован");
    });
    connect(close,&QPushButton::clicked,&dialog,&QDialog::accept);
    auto find=new QShortcut(QKeySequence::Find,&dialog);
    connect(find,&QShortcut::activated,query,[query]{query->setFocus();query->selectAll();});
    refresh();
    query->setFocus();
    dialog.exec();
}
