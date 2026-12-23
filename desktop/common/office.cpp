#include "office.h"
#include <QSvgRenderer>

QIcon glyph(const QString &name, const QString &color) {
    static QHash<QString, QIcon> cache;
    auto key = name + color;
    if (!cache.contains(key)) {
        QFile svg(":/icons/" + name + ".svg");
        if (!svg.open(QIODevice::ReadOnly)) {
            qWarning() << "Нет значка" << name;
            return {};
        }
        QSvgRenderer renderer(svg.readAll().replace("currentColor", color.toUtf8()));
        QIcon icon;
        for (int size : {16, 18, 24, 28, 32, 48, 64}) {
            QPixmap pix(size, size);
            pix.fill(Qt::transparent);
            QPainter painter(&pix);
            renderer.render(&painter);
            painter.end();
            icon.addPixmap(pix);
        }
        cache.insert(key, icon);
    }
    return cache.value(key);
}

QHBoxLayout *row(QWidget *p, int gap) {
    auto line = new QHBoxLayout(p);
    line->setSpacing(gap);
    line->setContentsMargins(0, 0, 0, 0);
    return line;
}
QVBoxLayout *column(QWidget *p, int gap) {
    auto box = new QVBoxLayout(p);
    box->setSpacing(gap);
    box->setContentsMargins(0, 0, 0, 0);
    return box;
}

void writeBytes(const QString &path, const QByteArray &data) {
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly) || file.write(data) != data.size() || !file.commit())
        throw file.errorString();
}

void configureApp(QApplication &app, const QString &edition) {
    app.setOrganizationName("Rusty Office");
    app.setApplicationName("Rusty Office " + edition);
    app.setApplicationVersion("0.9.1-beta.1");
    app.setDesktopFileName("rusty-office-" + edition.toLower());
    app.setWindowIcon(QIcon(":/app.svg"));
    app.setStyle("Fusion");
    app.setPalette(app.style()->standardPalette());
    auto translator = new QTranslator(&app);
    if (translator->load("qtbase_ru", QLibraryInfo::location(QLibraryInfo::TranslationsPath)))
        app.installTranslator(translator);
}

OfficeWindow::OfficeWindow(QString name) : edition(name) {
    bool blue = edition == "Blue";
    accent = blue ? "#2054ad" : "#107354";
    tint = blue ? "#e1edff" : "#dcf4ea";
    extension = blue ? "docx" : "xlsx";
    QFile style(":/style.qss");
    style.open(QIODevice::ReadOnly);
    qApp->setStyleSheet(QString::fromUtf8(style.readAll()).replace("@accent", accent).replace("@tint", tint));
    setAcceptDrops(true);
    resize(1240, 820);
    auto root = new QWidget;
    root->setObjectName("root");
    setCentralWidget(root);
    auto layout = column(root, 0);
    auto band = new QWidget;
    band->setObjectName("band");
    layout->addWidget(band);
    auto top = row(band, 5);
    top->setContentsMargins(12, 3, 12, 3);
    auto mark = new QLabel;
    mark->setPixmap(windowIcon().pixmap(27));
    top->addWidget(mark);
    auto brand = new QLabel(qApp->applicationName());
    brand->setObjectName("brand");
    top->addWidget(brand);
    top->addSpacing(14);
    auto quick = [&](QString icon, QString text, Action fn) {
        return button(top, icon, text, fn, false, false, "#ffffff");
    };
    quick("save", "Сохранить (Ctrl+S)", [this] { save(); });
    undoButton = quick("undo-2", "Отменить (Ctrl+Z)", [this] { history(false); });
    redoButton = quick("redo-2", "Повторить (Ctrl+Y)", [this] { history(true); });
    caption->setObjectName("caption");
    caption->setAlignment(Qt::AlignCenter);
    caption->setTextFormat(Qt::PlainText);
    caption->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    top->addWidget(caption, 1);
    search->setObjectName("search");
    search->setFixedWidth(235);
    search->setPlaceholderText("Поиск команд    Alt+Q");
    search->addAction(glyph("search", "#4a607d"), QLineEdit::LeadingPosition);
    search->setClearButtonEnabled(true);
    top->addWidget(search);
    connect(qApp, &QApplication::focusChanged, this, [this](QWidget *old, QWidget *now) {
        if (now == search && old && old->window() == this)
            previousFocus = old;
    });
    shortcut(QKeySequence("Alt+Q"), [this] {
        if (focusing)
            findChild<QToolButton *>("focusMode")->click();
        search->setFocus();
        search->selectAll();
    });
    auto strip = new QWidget;
    strip->setObjectName("tabstrip");
    layout->addWidget(strip);
    auto nav = row(strip);
    nav->setContentsMargins(7, 0, 10, 0);
    auto file = new QToolButton;
    file->setText("Файл");
    file->setObjectName("file");
    file->setMenu(files);
    file->setPopupMode(QToolButton::InstantPopup);
    nav->addWidget(file);
    tabs->setDrawBase(false);
    tabs->setExpanding(false);
    nav->addWidget(tabs);
    nav->addStretch();
    auto fold = button(
        nav, "chevron-up", "Свернуть ленту", [] {}, false, true);
    fold->setObjectName("foldRibbon");
    connect(fold, &QToolButton::toggled, this,
            [this, fold](bool on) {
        fold->setIcon(glyph(on ? "chevron-down" : "chevron-up"));
        fold->setToolTip(on ? "Развернуть ленту (Ctrl+F1)" : "Свернуть ленту (Ctrl+F1)");
        QSettings().setValue("ribbonFolded", on);
        ribbon->setVisible(!on && !focusing);
    });
    fold->setChecked(QSettings().value("ribbonFolded", false).toBool());
    shortcut(QKeySequence("Ctrl+F1"), [fold] { fold->click(); });
    connect(tabs, &QTabBar::tabBarClicked, this, [fold](int) {
        if (fold->isChecked())
            fold->click();
    });
    connect(tabs, &QTabBar::currentChanged, ribbon, &QStackedWidget::setCurrentIndex);
    ribbon->setObjectName("tools");
    ribbon->setFixedHeight(96);
    layout->addWidget(ribbon);
    body = column(nullptr, 0);
    layout->addLayout(body, 1);
    fileAction("file-plus-2", "Создать", QKeySequence::New, [this] { openFile({}); });
    fileAction("book-open", "Создать по шаблону…", {}, [this, blue] {
        auto filter = blue ? "Шаблоны Word (*.dotx *.dotm *.DOTX *.DOTM)"
                           : "Шаблоны Excel (*.xltx *.xltm *.XLTX *.XLTM)";
        auto name = QFileDialog::getOpenFileName(this, "Создать по шаблону", {}, filter);
        if (!name.isEmpty())
            openFile(name, true);
    });
    fileAction("folder-open", "Открыть…", QKeySequence::Open, [this] { chooseFile(); });
    recent->setTitle("Недавние");
    recent->setIcon(glyph("file-clock"));
    files->addMenu(recent);
    recent->setObjectName("recentDocuments");
    recent->setToolTipsVisible(true);
    connect(recent, &QMenu::aboutToShow, this, &OfficeWindow::populateRecent);
    fileAction("history", "История версий…", {}, [this] { showVersions(path); })->setObjectName("versions");
    files->addSeparator();
    fileAction("save", "Сохранить", QKeySequence::Save, [this] { save(); });
    fileAction("save-all", "Сохранить как…", QKeySequence("Ctrl+Shift+S"), [this] { save(true); });
    fileAction("file-check-2", "Сохранить как шаблон…", {}, [this, blue] {
        if (extension.startsWith("dot") || extension.startsWith("xlt")) {
            save(true);
            return;
        }
        auto name = destination((blue ? QString("dot") : QString("xlt")) + extension.right(1));
        if (!name.isEmpty())
            saveTemplate(name);
    });
    shortcut(QKeySequence("F12"), [this] { save(true); });
    shortcut(QKeySequence::Undo, [this] { undoButton->click(); });
    shortcut(QKeySequence("Ctrl+Y"), [this] { redoButton->click(); });
    shortcut(QKeySequence("Ctrl+Shift+Z"), [this] { redoButton->click(); });
    statusBar()->setSizeGripEnabled(false);
    statusBar()->addWidget(detail, 1);
    state->setTextFormat(Qt::PlainText);
    statusBar()->addPermanentWidget(state);
    auto zoomBox = new QWidget;
    auto controls = row(zoomBox);
    auto focus = button(controls, "maximize-2", "Режим фокуса (F11)", [] {}, false, true);
    focus->setObjectName("focusMode");
    connect(focus, &QToolButton::toggled, this, [this, band, strip, fold, focus](bool enabled) {
        focusing = enabled;
        band->setVisible(!enabled);
        strip->setVisible(!enabled);
        ribbon->setVisible(!enabled && !fold->isChecked());
        focus->setToolTip(enabled ? "Вернуть ленту и меню (F11)" : "Режим фокуса (F11)");
        if (enabled)
            message("Чтобы вернуть ленту и меню, нажмите F11");
    });
    shortcut(QKeySequence("F11"), [focus] { focus->click(); });
    zoom->setRange(60, 200);
    zoom->setSingleStep(10);
    zoom->setValue(100);
    zoom->setFixedWidth(125);
    button(controls, "minus", "Уменьшить", [this] { setZoom(percent() - 10); });
    controls->addWidget(zoom);
    button(controls, "plus", "Увеличить", [this] { setZoom(percent() + 10); });
    zoomValue->setFixedWidth(65);
    zoomValue->setText("100 %");
    controls->addWidget(zoomValue);
    statusBar()->addPermanentWidget(zoomBox);
    connect(zoom, &QSlider::valueChanged, this, [this](int value) {
        zoomValue->setText(QString::number(value) + " %");
        scale(value);
    });
}

void OfficeWindow::start(QString file) {
    files->addSeparator();
    fileAction("file-check-2", "Проверить совместимость…", {}, [this] {
        if (worker.busy() || !commitPending())
            return;
        Obj report;
        templateSnapshot([&](Engine &doc) {
            report = doc.request({{"op", "compatibility"}}).toObject();
        });
        QDialog dialog(this);
        dialog.setWindowTitle("Проверка совместимости");
        auto layout = new QVBoxLayout(&dialog);
        auto type = report["format"].toString().toUpper();
        if (report["strict"].toBool())
            type += " Strict";
        if (report["read_only"].toBool())
            type += "   •   Только чтение";
        layout->addWidget(new QLabel(type));
        auto list = new QTreeWidget;
        list->setHeaderLabels({"Элемент", "Число", "Что проверить"});
        list->setRootIsDecorated(false);
        list->setAlternatingRowColors(true);
        list->setWordWrap(true);
        list->setSelectionMode(QAbstractItemView::NoSelection);
        layout->addWidget(list, 1);
        auto features = report["features"].toObject();
        auto show = [&](const char *id, QString name, QString hint) {
            int count = features[id].toInt();
            if (count)
                new QTreeWidgetItem(list, {name, QString::number(count), hint});
        };
        show("vba", "Проекты VBA", "Макросы не выполняются. Сохраните исходное расширение файла.");
        show("activex", "ActiveX", "Проверьте элементы управления в Microsoft Office.");
        show("embedded", "Вложения", "Встроенные объекты могут не отображаться.");
        show("external_links", "Внешние ссылки", "Обновите данные связанной книги в Excel.");
        show("connections", "Источники данных", "Для обновления подключений и модели данных нужен Excel.");
        show("slicers", "Срезы и шкалы", "Сверьте состояние фильтров в Excel.");
        show("pivots", "Сводные таблицы", "Green обновляет только поддерживаемые отчёты, созданные здесь.");
        show("tables", "Таблицы Excel", "Структурные изменения листов могут быть недоступны.");
        show("hidden_sheets", "Скрытые листы", "Проверьте содержимое скрытых листов перед отправкой книги.");
        show("very_hidden_sheets", "Листы VeryHidden", "Такие листы не видны в обычном списке скрытых листов Excel.");
        show("manual_calculation", "Ручной пересчёт", "Перед сравнением итогов пересчитайте книгу в Excel.");
        show("iteration", "Итерационные вычисления", "Сверьте результат и точность расчёта циклических ссылок.");
        show("incomplete_calculation", "Неполный пересчёт", "Некоторые результаты могут отсутствовать. Пересчитайте книгу в Excel.");
        show("error_cells", "Ошибки в ячейках", "В файле сохранены значения ошибок. Проверьте формулы и ссылки.");
        show("threaded_comment_parts", "Части с обсуждениями", "Проверьте ответы на комментарии в Excel.");
        show("special_formulas", "Особые формулы", "Сверьте пересчёт групповых формул, массивов и таблиц подстановки.");
        show("protected_sheets", "Защищённые листы", "Запись на защищённые листы ограничена.");
        show("conditional", "Условные форматы", "Некоторые правила и значки могут не отображаться.");
        show("validations", "Проверки данных", "Сверьте ограничения ввода и выпадающие списки.");
        show("charts", "Диаграммы", "Сверьте подписи, значения рядов и расположение объектов.");
        show("revisions", "Исправления", "Вложенные правки, перемещения и изменения стилей требуют проверки в Word.");
        show("comments", "Ссылки на примечания", "Проверьте метки примечаний и ответы в Word.");
        show("note_references", "Ссылки на сноски", "Сверьте нумерацию и размещение сносок после правок.");
        show("story_references", "Ссылки на колонтитулы", "Один колонтитул может использоваться в нескольких разделах.");
        show("fields", "Поля Word", "Проверьте обновляемые значения и ссылки.");
        show("controls", "Поля формы", "Проверьте привязки и содержимое полей.");
        show("equations", "Уравнения", "Сверьте математические символы и положение формул.");
        show("floating", "Рисунки и фигуры", "Проверьте обтекание и расположение на странице.");
        show("imported", "Вставки из файлов", "Проверьте импортированное содержимое в Word.");
        list->resizeColumnToContents(0);
        list->resizeColumnToContents(1);
        if (!list->topLevelItemCount()) {
            list->hide();
            layout->addWidget(new QLabel("В проверенных частях известных признаков риска не найдено."));
        }
        auto note = new QLabel;
        note->setWordWrap(true);
        int skipped = report["skipped_parts"].toInt();
        note->setText((skipped ? QString("Пропущено частей документа — %1. ").arg(skipped) : QString()) +
                      "Проверка учитывает отдельные элементы разметки. Сверьте результат на копии файла.");
        layout->addWidget(note);
        auto buttons = new QDialogButtonBox(QDialogButtonBox::Close);
        connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
        layout->addWidget(buttons);
        dialog.resize(qMin(760, qMax(400, width() - 48)), list->topLevelItemCount() ? 400 : 175);
        dialog.exec();
    });
    fileAction("info", "О программе", {}, [this] {
        QMessageBox::about(this, qApp->applicationName(),
                           qApp->applicationName() + "\n" + qApp->applicationVersion() +
                               "\n\nЛокальный редактор " + extension.toUpper() +
                               " для Альт.\nЯдро Rusty-office 0.9.1 beta 1 • Qt 5 • Значки Lucide\n\nСохраняйте "
                               "копии важных документов. Поддержка формата неполная.");
    });
    fileAction("x", "Закрыть", QKeySequence::Close, [this] { close(); });
    for (auto action : files->actions()) {
        if (action->isSeparator() || action->menu())
            continue;
        auto label = action->text();
        if (!action->shortcut().isEmpty())
            label += " (" + action->shortcut().toString() + ")";
        if (!commands.contains(label))
            menuCommands.insert(label, action);
    }
    auto labels = commands.keys() + menuCommands.keys();
    labels.sort(Qt::CaseInsensitive);
    auto complete = new QCompleter(labels, this);
    complete->setFilterMode(Qt::MatchContains);
    complete->setCaseSensitivity(Qt::CaseInsensitive);
    search->setCompleter(complete);
    search->installEventFilter(this);
    connect(complete, QOverload<const QString &>::of(&QCompleter::activated), this,
            [this](const QString &text) { finishSearch(text); });
    connect(search, &QLineEdit::returnPressed, this, [this, complete] {
        auto typed = search->text().trimmed();
        if (typed.isEmpty())
            return;
        if (commands.contains(typed) || menuCommands.contains(typed))
            finishSearch(typed);
        else if (complete->completionCount() == 1)
            finishSearch(complete->currentCompletion());
        else
            complete->complete();
    });
    for (auto view : findChildren<QAbstractScrollArea *>()) {
        if (qobject_cast<QGraphicsView *>(view) || qobject_cast<QTableView *>(view))
            view->viewport()->installEventFilter(this);
    }
    auto size = screen()->availableGeometry().size();
    resize(qMin(width(), size.width() - 20), qMin(height(), size.height() - 55));
    show();
    if (!openFile({})) {
        close();
        return;
    }
    if (!file.isEmpty())
        openFile(file);
}

void OfficeWindow::finishSearch(QString command) {
    if (!command.isEmpty() && search->text().isEmpty())
        return;
    search->clear();
    search->completer()->popup()->hide();
    if (previousFocus && previousFocus->isVisible())
        previousFocus->setFocus();
    else
        search->clearFocus();
    if (command.isEmpty())
        return;
    QTimer::singleShot(0, this, [this, command] {
        if (auto button = commands.value(command); button && button->isEnabled()) {
            if (button->menu() && button->popupMode() == QToolButton::InstantPopup)
                button->menu()->popup(search->mapToGlobal(QPoint(0, search->height())));
            else
                button->click();
        } else if (auto action = menuCommands.value(command); action && action->isEnabled())
            action->trigger();
        else
            message("Команда сейчас недоступна");
    });
}

bool OfficeWindow::eventFilter(QObject *watched, QEvent *event) {
    if (watched == search && (event->type() == QEvent::ShortcutOverride || event->type() == QEvent::KeyPress)
        && static_cast<QKeyEvent *>(event)->key() == Qt::Key_Escape) {
        event->accept();
        if (event->type() == QEvent::KeyPress)
            finishSearch();
        return true;
    }
    if (event->type() == QEvent::Wheel && watched != search) {
        auto wheel = static_cast<QWheelEvent *>(event);
        if (wheel->modifiers() == Qt::ControlModifier && wheel->angleDelta().y()) {
            wheelSteps += wheel->angleDelta().y();
            int ticks = wheelSteps / 120;
            wheelSteps %= 120;
            if (ticks && !worker.busy())
                setZoom(percent() + 10 * ticks);
            event->accept();
            return true;
        }
    }
    return QMainWindow::eventFilter(watched, event);
}

void OfficeWindow::shortcut(const QKeySequence &key, Action fn) {
    auto s = new QShortcut(key, this);
    connect(s, &QShortcut::activated, this, [this, fn] { attempt(fn); });
}

QAction *OfficeWindow::fileAction(QString icon, QString text, QKeySequence key, Action fn) {
    auto a = files->addAction(glyph(icon, accent), text, this, [this, fn] { attempt(fn); });
    a->setShortcut(key);
    addAction(a);
    return a;
}

namespace {
class ToolStrip final : public QScrollArea {
    void wheelEvent(QWheelEvent *event) override {
        auto bar = horizontalScrollBar();
        if (bar->maximum() > 0 && !event->angleDelta().x() && event->angleDelta().y()) {
            int amount = event->pixelDelta().y();
            bar->setValue(bar->value() - (amount ? amount : event->angleDelta().y()));
            event->accept();
            return;
        }
        QScrollArea::wheelEvent(event);
    }
};
} // namespace

QHBoxLayout *OfficeWindow::tab(QString title) {
    auto page = new QWidget;
    page->setObjectName("page");
    auto tools = row(page, 0);
    tools->setContentsMargins(3, 2, 3, 2);
    tools->setAlignment(Qt::AlignLeft);
    auto area = new ToolStrip;
    area->setFrameShape(QFrame::NoFrame);
    area->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    area->setWidgetResizable(true);
    area->setWidget(page);
    // Give the horizontal scrollbar its own space. A fixed viewport height
    // would clip the group captions at smaller window sizes and high DPI.
    auto fit = [this, area, page] {
        if (ribbon->currentWidget() != area)
            return;
        const auto bar = area->horizontalScrollBar();
        const int extra = bar->maximum() > 0 ? bar->sizeHint().height() : 0;
        const int height = qMax(96, page->minimumSizeHint().height() + 4) + extra;
        if (ribbon->height() != height)
            ribbon->setFixedHeight(height);
    };
    connect(area->horizontalScrollBar(), &QScrollBar::rangeChanged, area, fit, Qt::QueuedConnection);
    connect(ribbon, &QStackedWidget::currentChanged, area, fit, Qt::QueuedConnection);
    QTimer::singleShot(0, area, fit);
    ribbon->addWidget(area);
    tabs->addTab(title);
    return tools;
}

QVBoxLayout *OfficeWindow::group(QHBoxLayout *page, QString title) {
    auto panel = new QFrame;
    panel->setObjectName("group");
    auto box = column(panel, 0);
    box->setContentsMargins(4, 0, 4, 0);
    auto actions = column(nullptr, 2);
    actions->setAlignment(Qt::AlignCenter);
    box->addLayout(actions, 1);
    auto label = new QLabel(title);
    label->setAlignment(Qt::AlignCenter);
    label->setObjectName("groupTitle");
    box->addWidget(label);
    page->addWidget(panel);
    return actions;
}

QToolButton *OfficeWindow::button(QBoxLayout *box, QString icon, QString name, Action fn, bool large,
                                  bool toggle, QString color) {
    auto btn = new QToolButton;
    btn->setIcon(glyph(icon, color.isEmpty() ? (large ? accent : "#34445a") : color));
    btn->setText(name);
    btn->setToolTip(name);
    btn->setAccessibleName(name);
    btn->setCheckable(toggle);
    btn->setFocusPolicy(Qt::NoFocus);
    if (large) {
        btn->setObjectName("big");
        btn->setToolButtonStyle(Qt::ToolButtonTextUnderIcon);
        btn->setIconSize(QSize(28, 28));
    } else {
        btn->setIconSize(QSize(18, 18));
        btn->setFixedSize(27, 27);
    }
    connect(btn, &QToolButton::clicked, this, [this, fn] { attempt(fn); });
    box->addWidget(btn);
    commands.insert(name, btn);
    return btn;
}

QMenu *OfficeWindow::clipboardGroup(QHBoxLayout *page, Action paste, Action cut, Action copy) {
    auto g = group(page, "Буфер обмена");
    auto line = row();
    g->addLayout(line);
    auto pasteButton = button(line, "clipboard-paste", "Вставить", paste, true);
    pasteButton->setMinimumWidth(94);
    auto choices = new QMenu(pasteButton);
    pasteButton->setMenu(choices);
    pasteButton->setPopupMode(QToolButton::MenuButtonPopup);
    auto pair = column();
    line->addLayout(pair);
    button(pair, "scissors", "Вырезать (Ctrl+X)", cut);
    button(pair, "copy", "Копировать (Ctrl+C)", copy);
    return choices;
}

void OfficeWindow::viewGroup(QHBoxLayout *page) {
    auto g = group(page, "Масштаб");
    auto r = row();
    g->addLayout(r);
    button(r, "zoom-out", "Мельче", [this] { setZoom(percent() - 10); }, true);
    button(r, "maximize-2", "100 %", [this] { setZoom(100); }, true);
    button(r, "zoom-in", "Крупнее", [this] { setZoom(percent() + 10); }, true);
}

void OfficeWindow::dirty(bool yes) {
    modified = yes;
    updateTitle();
}
void OfficeWindow::updateTitle() {
    auto title = (path.isEmpty() ? (edition == "Blue" ? QString("Документ 1") : QString("Книга 1"))
                                 : QFileInfo(path).fileName());
    if (modified)
        title += "  •";
    caption->setToolTip(path);
    caption->setText(title);
    if (auto versions = files->findChild<QAction *>("versions"))
        versions->setEnabled(!path.isEmpty() && !converted);
    setWindowTitle(title + " — " + qApp->applicationName());
}
void OfficeWindow::remember() {
    if (path.isEmpty())
        return;
    QSettings settings;
    auto items = settings.value("recent").toStringList();
    items.removeAll(path);
    items.prepend(path);
    settings.setValue("recent", QStringList(items.mid(0, 10)));
}
void OfficeWindow::message(const QString &text) { statusBar()->showMessage(text, 4500); }
bool OfficeWindow::attempt(const Action &fn) {
    if (worker.busy())
        return false;
    QString error;
    try {
        fn();
        return true;
    } catch (const QString &e) {
        error = e;
    } catch (const std::exception &e) {
        error = QString::fromUtf8(e.what());
    }
    QMessageBox box(QMessageBox::Warning, qApp->applicationName(), {}, QMessageBox::Ok, this);
    box.setTextFormat(Qt::PlainText);
    box.setText(error);
    box.exec();
    return false;
}
bool OfficeWindow::mayDiscard() {
    if (worker.busy() || !commitPending())
        return false;
    if (!modified)
        return true;
    auto choice = QMessageBox::question(
        this, "Несохранённые изменения", "Сохранить изменения перед закрытием?",
        QMessageBox::Save | QMessageBox::Discard | QMessageBox::Cancel, QMessageBox::Save);
    return choice == QMessageBox::Discard || (choice == QMessageBox::Save && save());
}
void OfficeWindow::closeEvent(QCloseEvent *event) {
    if (mayDiscard())
        event->accept();
    else
        event->ignore();
}
void OfficeWindow::dragEnterEvent(QDragEnterEvent *event) {
    auto urls = event->mimeData()->urls();
    if (urls.size() == 1 && urls.first().isLocalFile() &&
        Engine::extensions(edition == "Blue").contains(QFileInfo(urls.first().toLocalFile()).suffix().toLower()))
        event->acceptProposedAction();
}
void OfficeWindow::dropEvent(QDropEvent *event) {
    auto urls = event->mimeData()->urls();
    if (urls.size() == 1 && urls.first().isLocalFile() && openFile(urls.first().toLocalFile()))
        event->acceptProposedAction();
}
void OfficeWindow::chooseFile() {
    bool word = edition == "Blue";
    QStringList masks;
    for (const auto &ext : Engine::extensions(word))
        masks << "*." + ext << "*." + ext.toUpper();
    auto filter = QString("%1 (%2)").arg(word ? "Word" : "Excel").arg(masks.join(' '));
    auto name = QFileDialog::getOpenFileName(this, "Открыть", {}, filter);
    if (!name.isEmpty())
        openFile(name);
}
bool OfficeWindow::openFile(QString name, bool asTemplate) {
    bool legacy = Engine::requiresImport(name);
    if (legacy && QMessageBox::question(
                      this, "Импорт документа",
                      "Для преобразования нужен установленный LibreOffice. Открывайте только файлы, "
                      "источнику которых доверяете. Оформление и формулы могут измениться, "
                      "макросы не переносятся. Импортировать копию?",
                      QMessageBox::Yes | QMessageBox::No, QMessageBox::No) != QMessageBox::Yes)
        return false;
    if (!mayDiscard())
        return false;
    return attempt([&] {
        if (!name.isEmpty())
            name = QFileInfo(name).absoluteFilePath();
        loadDocument(name, asTemplate);
        statusBar()->clearMessage();
        path = asTemplate ? QString() : name;
        converted = legacy;
        extension = name.isEmpty() || legacy ? (edition == "Blue" ? "docx" : "xlsx")
                                             : QFileInfo(name).suffix().toLower();
        if (asTemplate)
            extension = (edition == "Blue" ? QString("doc") : QString("xls")) + extension.right(1);
        dirty(false);
        remember();
        if (asTemplate)
            message(extension.endsWith('m') ? "Создана копия по шаблону. Макросы сохранены, но не запускаются."
                                            : "Создана копия по шаблону. Исходный файл не изменён.");
        else if (converted)
            message("Импортировано. При сохранении выберите новый файл " + extension.toUpper() + ".");
        else if (extension.endsWith('m'))
            message("Макросы не выполняются. При сохранении они остаются в файле.");
    });
}

QString OfficeWindow::destination(const QString &suffix, QString suggested) {
    QFileDialog dlg(this, "Сохранить как", {}, suffix.toUpper() + " (*." + suffix + ")");
    if (!path.isEmpty())
        dlg.setDirectory(QFileInfo(path).absolutePath());
    dlg.setDefaultSuffix(suffix);
    dlg.setAcceptMode(QFileDialog::AcceptSave);
    if (suggested.isEmpty())
        suggested = path.isEmpty() ? caption->text().remove("  •") : QFileInfo(path).completeBaseName();
    dlg.selectFile(suggested + "." + suffix);
    if (dlg.exec() != QDialog::Accepted)
        return {};
    auto name = dlg.selectedFiles().first();
    if (!name.endsWith("." + suffix, Qt::CaseInsensitive))
        throw QString("Ожидается расширение .") + suffix;
    return name;
}
bool OfficeWindow::save(bool as) {
    if (worker.busy() || !commitPending())
        return false;
    bool done = false;
    attempt([&] {
        auto name = path;
        bool copy = needsCopy() || extension.startsWith("dot") || extension.startsWith("xlt");
        if (as || path.isEmpty() || converted || copy)
            name = destination(extension, copy && !converted && !path.isEmpty()
                                              ? QFileInfo(path).completeBaseName() + " — копия" : QString());
        if (!name.isEmpty())
            done = saveFile(name);
    });
    return done;
}
bool OfficeWindow::saveTemplate(const QString &name) {
    if (worker.busy() || !commitPending())
        return false;
    return attempt([&] {
        templateSnapshot([&](Engine &doc) {
            doc.file({{"op", "save_template"}, {"path", name}});
        });
        message("Шаблон сохранён. Текущий документ остаётся открытым.");
    });
}

bool OfficeWindow::saveFile(QString name) {
    return attempt([&] {
        if (!name.endsWith("." + extension, Qt::CaseInsensitive))
            throw QString("Ожидается расширение .") + extension;
        if (!path.isEmpty() &&
            (needsCopy() || converted || extension.startsWith("dot") || extension.startsWith("xlt")) &&
            QFileInfo(name) == QFileInfo(path))
            throw QString("Выберите другое имя, чтобы сохранить оригинал.");
        storeDocument(name);
        converted = false;
        path = name;
        dirty(false);
        remember();
        message("Сохранено");
    });
}

QSizeF paperSize(const Obj &setup) {
    static const QMap<QString, QSizeF> sizes{{"a3", {297, 420}},
                                             {"a4", {210, 297}},
                                             {"a5", {148, 210}},
                                             {"letter", {215.9, 279.4}},
                                             {"legal", {215.9, 355.6}}};
    auto size = sizes.value(setup["paper"].toString(), sizes.value("a4"));
    return setup["orientation"] == "landscape" ? size.transposed() : size;
}

Obj pageDialog(QWidget *parent, Obj current, bool spreadsheet) {
    QDialog dialog(parent);
    dialog.setWindowTitle("Параметры страницы");
    auto form = new QFormLayout(&dialog);
    auto paper = new QComboBox;
    for (QString name : {"A4", "A3", "A5", "Letter", "Legal"})
        paper->addItem(name, name.toLower());
    paper->setCurrentIndex(qMax(0, paper->findData(current["paper"].toString())));
    form->addRow("Бумага", paper);
    auto orientation = new QComboBox;
    orientation->addItem("Книжная", "portrait");
    orientation->addItem("Альбомная", "landscape");
    orientation->setCurrentIndex(current["orientation"] == "landscape");
    form->addRow("Ориентация", orientation);
    QMap<QString, QDoubleSpinBox *> boxes;
    auto margin = [&](QString key, QString title) {
        auto box = new QDoubleSpinBox;
        box->setRange(0, 400);
        box->setSuffix(" мм");
        box->setValue(current["margins_mm"].toObject()[key].toDouble(20));
        form->addRow(title, box);
        boxes.insert(key, box);
    };
    margin("left", "Левое поле");
    margin("right", "Правое поле");
    margin("top", "Верхнее поле");
    margin("bottom", "Нижнее поле");
    QString key = spreadsheet ? "grid_lines" : "page_numbers";
    auto option = new QCheckBox(spreadsheet ? "Печатать сетку" : "Нумерация страниц (стр. 1 / 2)");
    option->setChecked(current[key].toBool());
    form->addRow(option);
    auto buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
    form->addRow(buttons);
    QObject::connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    QObject::connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    while (dialog.exec() == QDialog::Accepted) {
        Obj margins;
        for (auto i = boxes.begin(); i != boxes.end(); ++i)
            margins[i.key()] = i.value()->value();
        Obj result{{"paper", paper->currentData().toString()},
                   {"orientation", orientation->currentData().toString()},
                   {"margins_mm", margins},
                   {key, option->isChecked()}};
        auto size = paperSize(result);
        if (size.width() >= 1 + margins["left"].toDouble() + margins["right"].toDouble() &&
            size.height() >= 1 + margins["top"].toDouble() + margins["bottom"].toDouble())
            return result;
        QMessageBox::warning(parent, "Поля", "Уменьшите поля, чтобы на странице осталось место для текста.");
    }
    return {};
}

QComboBox *OfficeWindow::fontPicker(QBoxLayout *line, std::function<void(QString)> apply) {
    auto field = new QComboBox;
    field->setObjectName("fontFamily");
    field->setAccessibleName("Поиск шрифта");
    field->setToolTip("Найти шрифт по части названия (Ctrl+Shift+F)");
    field->setFixedWidth(155);
    field->setEditable(true);
    field->setInsertPolicy(QComboBox::NoInsert);
    field->addItems(QFontDatabase().families());
    field->lineEdit()->setPlaceholderText("Поиск шрифта");
    auto complete = field->completer();
    complete->setFilterMode(Qt::MatchContains);
    complete->setCaseSensitivity(Qt::CaseInsensitive);
    complete->setCompletionMode(QCompleter::PopupCompletion);
    complete->setMaxVisibleItems(12);
    line->addWidget(field);
    connect(field, QOverload<int>::of(&QComboBox::activated), this, [this, field, apply](int i) {
        if (i >= 0)
            attempt([&] { apply(field->itemText(i)); });
    });
    shortcut(QKeySequence("Ctrl+Shift+F"), [this, field] {
        tabs->setCurrentIndex(0);
        if (ribbon->isHidden())
            tabs->tabBarClicked(0);
        field->setFocus();
        field->lineEdit()->selectAll();
    });
    return field;
}

QToolButton *OfficeWindow::styleMenu(QBoxLayout *line, const Presets &items, std::function<Obj()> read,
                                     std::function<void(Obj)> apply) {
    auto trigger = button(line, "palette", "Стили ▾", [] {}, true);
    trigger->setPopupMode(QToolButton::InstantPopup);
    auto menu = new QMenu(trigger);
    menu->setObjectName("styles");
    trigger->setMenu(menu);
    connect(menu, &QMenu::aboutToShow, this, [this, menu, apply, read, items] {
        menu->clear();
        auto add = [&](QString title, Obj format) {
            QPixmap sample(24, 18);
            sample.fill(QColor("#" + format["fill"].toString("F1F4F8")));
            QPainter p(&sample);
            p.setPen(QColor("#" + format["color"].toString("203450")));
            QFont f(format["family"].toString("Liberation Sans"));
            f.setPixelSize(13);
            f.setBold(format["bold"].toBool());
            f.setItalic(format["italic"].toBool());
            p.setFont(f);
            p.drawText(sample.rect(), Qt::AlignCenter, "Aa");
            p.end();
            auto action = menu->addAction(QIcon(sample), title.replace("&", "&&"));
            action->setData(format);
            connect(action, &QAction::triggered, this,
                    [this, apply, format] { attempt([&] { apply(format); }); });
        };
        for (const auto &item : items)
            add(item.first, item.second);
        menu->addSeparator();
        const QString key = "styles/personal";
        const auto saved = QSettings().value(key).toMap();
        for (auto it = saved.begin(); it != saved.end(); ++it)
            add(it.key(), Obj::fromVariantMap(it.value().toMap()));
        menu->addAction("Сохранить текущий стиль…", this, [this, read, key] {
            attempt([&] {
                auto data = read();
                bool ok = false;
                auto title =
                    QInputDialog::getText(this, "Новый стиль", "Название", QLineEdit::Normal, {}, &ok)
                        .trimmed();
                if (!ok || title.isEmpty())
                    return;
                auto saved = QSettings().value(key).toMap();
                if (title.size() > 60)
                    throw QString("Укажите название до 60 символов.");
                if (saved.contains(title) &&
                    QMessageBox::question(this, "Стили", "Заменить существующий стиль?") != QMessageBox::Yes)
                    return;
                saved[title] = data.toVariantMap();
                QSettings().setValue(key, saved);
            });
        });
        if (!saved.isEmpty()) {
            auto remove = menu->addMenu("Удалить свой стиль");
            for (const auto &title : saved.keys())
                remove->addAction(title, this, [title, key] {
                    auto saved = QSettings().value(key).toMap();
                    saved.remove(title);
                    QSettings().setValue(key, saved);
                });
        }
    });
    return trigger;
}
