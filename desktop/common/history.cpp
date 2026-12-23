#include "office.h"

void OfficeWindow::populateRecent() {
    recent->clear();
    QSettings settings;
    auto pinned = settings.value("recentPinned").toStringList();
    auto items = settings.value("recent").toStringList();
    const auto current = path;
    if (!current.isEmpty()) {
        auto pin = recent->addAction(glyph("file-check-2", accent),
                                     pinned.contains(current) ? "Открепить текущий файл" : "Закрепить текущий файл");
        pin->setObjectName("pinDocument");
        connect(pin, &QAction::triggered, this, [current] {
            auto values = QSettings().value("recentPinned").toStringList();
            if (!values.removeAll(current))
                values.prepend(current);
            QSettings().setValue("recentPinned", values);
        });
    }
    const QFontMetrics font(recent->font());
    auto addEntry = [&](const QString &file, bool fixed) {
        QFileInfo info(file);
        auto label = info.fileName() + "     " + info.absolutePath();
        auto text = font.elidedText(label, Qt::ElideMiddle, qBound(250, screen()->availableGeometry().width()/2, 680));
        auto action = recent->addAction(glyph(fixed ? "file-check-2" : "file-clock", accent),
                                        text.replace("&", "&&"));
        action->setToolTip(file);
        action->setData(file);
        connect(action, &QAction::triggered, this, [this, file] {
            if (QFileInfo::exists(file)) {
                openFile(file);
                return;
            }
            // A missing file may still have its sibling .rusty-office store.
            QMessageBox box(QMessageBox::Information, "Файл не найден", {}, QMessageBox::Cancel, this);
            box.setTextFormat(Qt::PlainText);
            box.setText(file);
            auto history = box.addButton("История версий…", QMessageBox::ActionRole);
            auto remove = box.addButton("Убрать из списка", QMessageBox::ActionRole);
            box.exec();
            if (box.clickedButton() == history)
                attempt([&] { showVersions(file); });
            else if (box.clickedButton() == remove) {
                for (auto key : {"recent", "recentPinned"}) {
                    auto paths = QSettings().value(key).toStringList();
                    paths.removeAll(file);
                    QSettings().setValue(key, paths);
                }
            }
        });
    };
    if (!pinned.isEmpty()) {
        recent->addSection("Закреплённые");
        for (const auto &file : pinned) {
            items.removeAll(file);
            addEntry(file, true);
        }
    }
    if (!items.isEmpty()) {
        recent->addSection("Недавние");
        for (const auto &file : items)
            addEntry(file, false);
        recent->addSeparator();
        auto clear = recent->addAction("Очистить незакреплённые", [] { QSettings().remove("recent"); });
        clear->setObjectName("clearRecent");
    }
    if (recent->isEmpty())
        recent->addAction("Список пуст")->setEnabled(false);
}

void OfficeWindow::showVersions(const QString &source) {
    if (source.isEmpty() || Engine::requiresImport(source)) {
        message("История будет доступна после сохранения в формате Office Open XML.");
        return;
    }
    Array versions;
    worker.run([&](Engine &) {
        Engine separate;
        versions = separate.versions(source);
    });
    QDialog dialog(this);
    dialog.setObjectName("versionHistory");
    dialog.setWindowTitle("История версий");
    auto layout = new QVBoxLayout(&dialog);
    auto label = new QLabel;
    label->setTextFormat(Qt::PlainText);
    label->setText(QFontMetrics(label->font()).elidedText(QFileInfo(source).fileName(), Qt::ElideMiddle, 500));
    label->setToolTip(source);
    label->setStyleSheet("font-weight:bold; padding:6px 0;");
    layout->addWidget(label);
    auto list = new QTreeWidget;
    list->setHeaderLabels({"Дата и время", "Версия", "Размер"});
    list->setRootIsDecorated(false);
    list->setAlternatingRowColors(true);
    list->setSelectionMode(QAbstractItemView::SingleSelection);
    for (auto item : versions) {
        auto entry = item.toObject();
        auto time = QDateTime::fromMSecsSinceEpoch(qint64(entry["timestamp_ms"].toDouble()));
        auto kind = entry["kind"].toString();
        auto text = kind == "saved" ? "Сохранённая" : kind == "backup" ? "До замены" : "Черновик";
        auto size = QLocale(QLocale::Russian).formattedDataSize(qint64(entry["size"].toDouble()));
        auto row = new QTreeWidgetItem(list, {time.toString("dd.MM.yyyy   HH:mm:ss"), text, size});
        row->setData(0, Qt::UserRole, entry["id"].toString());
        row->setToolTip(0, entry["sha256"].toString());
        row->setSizeHint(0, QSize(186, 30));
    }
    list->setColumnWidth(0, 205);
    list->setColumnWidth(1, 150);
    list->setVisible(!versions.isEmpty());
    if (!versions.isEmpty())
        list->setCurrentItem(list->topLevelItem(0));
    layout->addWidget(list, 1);
    auto hint = new QLabel(versions.isEmpty() ? "Сохранённых версий для этого пути пока нет." :
        "Выберите версию и сохраните её в отдельный файл. Открытый документ и его правки сохранятся в окне.");
    hint->setWordWrap(true);
    layout->addWidget(hint);
    auto buttons = new QDialogButtonBox(QDialogButtonBox::Close);
    auto copy = buttons->addButton("Восстановить копию…", QDialogButtonBox::ActionRole);
    copy->setEnabled(!versions.isEmpty());
    layout->addWidget(buttons);
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    connect(copy, &QPushButton::clicked, &dialog, [&] {
        attempt([&] {
            if (!list->currentItem())
                return;
            auto id = list->currentItem()->data(0, Qt::UserRole).toString();
            auto name = destination(QFileInfo(source).suffix().toLower(),
                                    QFileInfo(source).completeBaseName() + " — восстановлено");
            if (name.isEmpty())
                return;
            worker.run([&](Engine &) { Engine::restoreCopy(source, id, name); });
            dialog.accept();
            message("Копия сохранена — " + name);
        });
    });
    connect(list, &QTreeWidget::itemDoubleClicked, copy, &QPushButton::click);
    dialog.resize(560, versions.isEmpty() ? 155 : 370);
    dialog.exec();
}
