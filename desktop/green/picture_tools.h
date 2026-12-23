#pragma once
void Green::pictureTools(QHBoxLayout *insert) {
    auto add = row();
    group(insert, "Иллюстрации")->addLayout(add);
    insertTools << button(add, "green-image", "Рисунок", [this] {
        if (commitPending()) pictures->insertFile();
    }, true);
    button(add, "list", "Рисунки листа", [this] {
        if (commitPending()) pictures->choose();
    }, true);
    auto bar = ribbonTabs();
    int index = bar->count();
    auto picture = tab("Формат рисунка");
    auto edit = row();
    group(picture, "Изменить")->addLayout(edit);
    QList<QToolButton *> updates;
    updates << button(edit, "scaling", "Размер и положение", [this] { pictures->properties(); }, true)
            << button(edit, "replace", "Заменить", [this] { pictures->replaceFile(); }, true)
            << button(edit, "rotate-ccw", "Повернуть влево", [this] { pictures->rotate(); }, true);
    auto data = row();
    group(picture, "Рисунок")->addLayout(data);
    button(data, "copy", "Копировать рисунок", [this] { pictures->copy(false); }, true);
    auto remove = button(data, "eraser", "Удалить рисунок", [this] { pictures->remove(); }, true);
    button(data, "x", "Снять выделение", [this] { pictures->reset(); }, true);
    auto sizes = group(picture, "Размер");
    auto dimension = [sizes](QString name, QString id) {
        auto line = row();
        sizes->addLayout(line);
        auto label = new QLabel(name);
        label->setFixedWidth(64);
        line->addWidget(label);
        auto value = new QSpinBox;
        value->setRange(1,8192);
        value->setSuffix(" пкс");
        value->setObjectName(id);
        value->setAccessibleName(name);
        value->setFixedWidth(108);
        line->addWidget(value);
        return value;
    };
    auto width = dimension("Ширина","pictureWidth");
    auto height = dimension("Высота","pictureHeight");
    auto scale = group(picture, "Масштаб");
    auto lock = new QCheckBox("Сохранять пропорции");
    lock->setChecked(true);
    scale->addWidget(lock);
    auto apply = row();
    scale->addLayout(apply);
    auto applySize = [this,width,height] { pictures->setPictureSize({width->value(),height->value()}); };
    auto accept = new QPushButton("Применить");
    auto original = new QPushButton("Сбросить");
    original->setToolTip("Вернуть исходный размер рисунка");
    apply->addWidget(accept);
    apply->addWidget(original);
    connect(accept, &QPushButton::clicked, this, [this,applySize] { attempt(applySize); });
    connect(original, &QPushButton::clicked, this, [this] { attempt([this] { pictures->originalSize(); }); });
    for (auto field : {width, height}) {
        connect(field, QOverload<int>::of(&QSpinBox::valueChanged), this, [=](int value) {
            auto base = pictures->pictureSize();
            if (!lock->isChecked() || base.isEmpty()) return;
            auto other = field == width ? height : width;
            QSignalBlocker guard(other);
            double ratio = double(base.width()) / base.height();
            other->setValue(qRound(field == width ? value/ratio : value*ratio));
        });
        connect(field->findChild<QLineEdit *>(), &QLineEdit::returnPressed, this,
                [this,applySize] { attempt(applySize); });
    }
    bar->setTabVisible(index, false);
    pictures->activeChanged = [this, bar, index, updates, remove, width, height, accept, original, lock, previous = 0](bool active, bool enabled) mutable {
        for (auto tool : updates)
            tool->setEnabled(enabled);
        remove->setEnabled(active && !cells->locked);
        width->setEnabled(enabled);
        height->setEnabled(enabled);
        accept->setEnabled(enabled);
        original->setEnabled(enabled);
        lock->setEnabled(enabled);
        if (active) {
            QSignalBlocker w(width), h(height);
            const auto size = pictures->pictureSize();
            width->setValue(size.width());
            height->setValue(size.height());
            if (bar->currentIndex() != index)
                previous = bar->currentIndex();
            bar->setTabVisible(index, true);
            bar->setCurrentIndex(index);
        } else {
            if (bar->currentIndex() == index)
                bar->setCurrentIndex(previous);
            bar->setTabVisible(index, false);
        }
    };
}
