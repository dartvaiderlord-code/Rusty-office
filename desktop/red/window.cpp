#include "window.h"
#include <QtConcurrent>
#include <QSvgRenderer>

namespace Red {
namespace {
QIcon icon(QString name, QString color = "#394757") {
    QFile file(":/red/icons/" + name + ".svg");
    file.open(QIODevice::ReadOnly);
    QSvgRenderer svg(file.readAll().replace("currentColor", color.toUtf8()));
    QIcon result;
    for (int width : {16, 20, 24, 32, 40, 64}) {
        QPixmap pix(width, width);
        pix.fill(Qt::transparent);
        QPainter p(&pix);
        svg.render(&p);
        p.end();
        result.addPixmap(pix);
    }
    return result;
}
QLabel *label(QString text, QString name = {}) {
    auto l = new QLabel;
    l->setObjectName(name);
    l->setTextFormat(Qt::PlainText);
    l->setText(text);
    return l;
}
QLabel *hintLabel(QString text) {
    auto l = label(text, "hint");
    l->setWordWrap(true);
    return l;
}
QHBoxLayout *bar(QVBoxLayout *box, QString name, int padding = 5) {
    auto panel = new QFrame;
    panel->setObjectName(name);
    box->addWidget(panel);
    auto line = new QHBoxLayout(panel);
    line->setSpacing(5);
    line->setContentsMargins(15, padding, 15, padding);
    return line;
}
void separator(QHBoxLayout *line) {
    auto rule = new QFrame;
    rule->setObjectName("rule");
    rule->setFixedSize(1, 21);
    line->addSpacing(6);
    line->addWidget(rule);
    line->addSpacing(6);
}
QToolButton *button(QHBoxLayout *line, QString image, QString text, std::function<void()> fn,
                    bool toggle = false, QString caption = {}) {
    auto b = new QToolButton;
    b->setIcon(icon(image));
    b->setIconSize(QSize(19, 19));
    b->setToolTip(text);
    b->setAccessibleName(text);
    b->setCheckable(toggle);
    b->setFocusPolicy(Qt::NoFocus);
    if (!caption.isEmpty()) {
        b->setText(caption);
        b->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    }
    QObject::connect(b, &QToolButton::clicked, b, fn);
    line->addWidget(b);
    return b;
}

bool validProgram(const QString &name) {
    QFileInfo file(name);
    return file.isAbsolute() && file.isFile() && file.isExecutable() &&
           file.canonicalFilePath() != QFileInfo(QCoreApplication::applicationFilePath()).canonicalFilePath();
}

struct Loaded {
    Result result;
    PdfPtr pdf;
};
} // namespace

void setup(QApplication &app) {
    app.setApplicationName("Red");
    app.setApplicationDisplayName("Red");
    app.setOrganizationName("Rusty Office");
    app.setDesktopFileName("rusty-office-red");
    app.setApplicationVersion("0.2.0");
    app.setWindowIcon(QIcon(":/red/red.svg"));
    app.setStyle("Fusion");
    app.setPalette(app.style()->standardPalette());
    auto tr = new QTranslator(&app);
    if (tr->load("qtbase_ru", QLibraryInfo::location(QLibraryInfo::TranslationsPath)))
        app.installTranslator(tr);
    QFile style(":/red/style.qss");
    style.open(QIODevice::ReadOnly);
    app.setStyleSheet(QString::fromUtf8(style.readAll()));
}

// External viewers need a path. Give each launch a private disposable copy,
// never the cache or the input directory. A single-instance viewer may hand
// the request to an existing process before it opens the temporary file.
QString handoff(const Options &options, const QByteArray &pdf) {
    auto temp = std::make_shared<QTemporaryDir>(QDir::tempPath() + "/red-view-XXXXXX");
    auto path = temp->filePath("Red.pdf");
    if (!temp->isValid() || !writePrivate(path, pdf))
        return "Не удалось создать временный PDF.";
    const QString failed = "Внешняя программа недоступна. Документ можно прочитать в Red.";
    auto hold = std::make_shared<QEventLoopLocker>();
    if (options.destination == Destination::System) {
        if (!QDesktopServices::openUrl(QUrl::fromLocalFile(path)))
            return failed;
        QTimer::singleShot(30000, qApp, [temp, hold] {});
        return {};
    }
    if (!validProgram(options.program))
        return failed;
    auto process = new QProcess(qApp);
    process->setStandardOutputFile(QProcess::nullDevice());
    process->setStandardErrorFile(QProcess::nullDevice());
    process->setStandardInputFile(QProcess::nullDevice());
    QElapsedTimer started;
    started.start();
    QObject::connect(process, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished), process,
                     [temp, hold, process, started] {
                         if (started.elapsed() < 1000)
                             QTimer::singleShot(5000, qApp, [temp, hold] {});
                         process->deleteLater();
                     });
    process->start(options.program, QStringList{path});
    if (!process->waitForStarted(2500)) {
        delete process;
        return failed;
    }
    return {};
}

Window::Window() {
    setWindowTitle("Red");
    setAcceptDrops(true);
    auto available = screen()->availableGeometry().size();
    resize(qMin(1200, available.width() - 30), qMin(860, available.height() - 55));
    conversionThread.setMaxThreadCount(1);
    conversionThread.setExpiryTimeout(-1);
    conversionThread.setStackSize(24 << 20);
    auto root = new QWidget;
    auto box = new QVBoxLayout(root);
    box->setContentsMargins(0, 0, 0, 0);
    box->setSpacing(0);
    setCentralWidget(root);
    panels = new QWidget(root);
    auto top = new QVBoxLayout(panels);
    top->setContentsMargins(0, 0, 0, 0);
    top->setSpacing(0);
    box->addWidget(panels);
    buildHeader(top);
    buildTools(top);
    buildSearch(box);
    buildBody(box);
    initDisplay();
    connect(reader, &Reader::pageChanged, this, [this](int n) {
        QSignalBlocker guard(number);
        number->setValue(n + 1);
    });
    connect(reader, &Reader::zoomChanged, this, [this](int value, int mode) {
        zoom->setText(QString::number(value) + " %");
        width->setChecked(mode == Reader::Width);
        whole->setChecked(mode == Reader::Whole);
    });
    connect(reader, &Reader::feedback, this, [this](const QString &text) { message(text); });
    connect(reader, &Reader::copied, this, [this] { message("Текст скопирован", true); });
    connect(reader, &Reader::searchStatus, matches, &QLabel::setText);
    shortcut(QKeySequence::Open, [this] { select(); });
    shortcut(QKeySequence::Save, [this] { saveAs(); });
    shortcut(QKeySequence::Find, [this] { searchPanel(true); });
    shortcut(QKeySequence("Ctrl+G"), [this] {
        if (central->currentWidget() != book)
            return;
        if (!tools->isVisible()) {
            bool ok = false;
            const int page = QInputDialog::getInt(this, "Перейти на страницу", "Номер страницы",
                                                  number->value(), 1, number->maximum(), 1, &ok);
            if (ok)
                reader->goTo(page - 1);
            return;
        }
        number->setFocus();
        number->selectAll();
    });
    shortcut(QKeySequence("Ctrl+,"), [this] { settings(); });
    shortcut(QKeySequence("Ctrl+0"), [this] { reader->actualSize(); });
    shortcut(QKeySequence("Ctrl++"), [this] { reader->zoomBy(1); });
    shortcut(QKeySequence("Ctrl+="), [this] { reader->zoomBy(1); });
    shortcut(QKeySequence("Ctrl+-"), [this] { reader->zoomBy(-1); });
    shortcut(Qt::Key_F5, [this] {
        if (!input.isEmpty())
            open(input, false, true);
    });
    shortcut(Qt::Key_F11, [this] { fullscreenMode(!isFullScreen()); });
    shortcut(Qt::Key_Escape, [this] {
        if (searchBox->isVisible())
            searchPanel(false);
        else if (layoutMode == Layout::Reading)
            toggleReading();
        else if (layoutMode == Layout::Compact && panels->isVisible())
            floatPanels(false);
        else if (reader->hasSelection())
            reader->clearSelection();
        else if (isFullScreen())
            fullscreenMode(false);
    });
    shortcut(QKeySequence::Close, [this] { close(); });
}
void Window::shortcut(const QKeySequence &key, std::function<void()> fn) {
    connect(new QShortcut(key, this), &QShortcut::activated, this, fn);
}
void Window::buildHeader(QVBoxLayout *box) {
    auto line = bar(box, "header", 9);
    auto logo = label("");
    logo->setPixmap(windowIcon().pixmap(35));
    line->addWidget(logo);
    line->addWidget(label("Red", "name"));
    separator(line);
    auto names = new QVBoxLayout;
    names->setSpacing(1);
    title = label("Просмотр документов", "title");
    title->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    subtitle = label("Word и Excel", "sub");
    names->addWidget(title);
    names->addWidget(subtitle);
    line->addLayout(names, 1);
    button(line, "folder-open", "Открыть файл (Ctrl+O)", [this] { select(); }, false, "Открыть");
    save = button(
        line, "file-down", "Сохранить PDF как… (Ctrl+S)", [this] { saveAs(); }, false, "Сохранить PDF");
    save->setEnabled(false);
    external = button(line, "external-link", "Открыть во внешней программе", [this] {
        auto target = options;
        if (target.destination == Destination::Internal)
            target.destination = Destination::System;
        auto message = handoff(target, result.pdf);
        if (!message.isEmpty()) {
            notice->setText(message);
            notice->show();
        }
    });
    external->setEnabled(false);
    separator(line);
    preferences = button(line, "settings", "Настройки (Ctrl+,)", [this] { settings(); });
}
void Window::buildTools(QVBoxLayout *box) {
    auto line = bar(box, "tools");
    tools = line->parentWidget();
    sidebar = button(
        line, "panel-left", "Миниатюры",
        [this] {
            reader->navigation->setVisible(sidebar->isChecked());
            QSettings().setValue(layoutMode == Layout::Compact ? "compactSidebar" : "sidebar",
                                 sidebar->isChecked());
            reader->setFocus();
        },
        true);
    separator(line);
    button(line, "chevron-up", "Предыдущая страница", [this] { reader->goTo(reader->currentPage() - 1); });
    number->setButtonSymbols(QAbstractSpinBox::NoButtons);
    number->setAlignment(Qt::AlignCenter);
    number->setKeyboardTracking(false);
    number->setFixedWidth(58);
    number->setToolTip("Перейти на страницу (Ctrl+G)");
    connect(number, QOverload<int>::of(&QSpinBox::valueChanged), this,
            [this](int n) { reader->goTo(n - 1); });
    connect(number, &QSpinBox::editingFinished, this, [this] { reader->setFocus(); });
    line->addWidget(number);
    pages = label("из 1");
    line->addWidget(pages);
    button(line, "chevron-down", "Следующая страница", [this] { reader->goTo(reader->currentPage() + 1); });
    line->addStretch();
    button(line, "minus", "Уменьшить", [this] { reader->zoomBy(-1); });
    zoom = button(line, "plus", "Вернуть 100 %", [this] { reader->actualSize(); });
    zoom->setToolButtonStyle(Qt::ToolButtonTextOnly);
    zoom->setText("100 %");
    zoom->setFixedWidth(66);
    button(line, "plus", "Увеличить", [this] { reader->zoomBy(1); });
    separator(line);
    width = button(line, "move-horizontal", "По ширине", [this] { reader->setMode(Reader::Width); }, true);
    whole = button(line, "scan", "Страница целиком", [this] { reader->setMode(Reader::Whole); }, true);
    line->addStretch();
    button(line, "copy", "Копировать выделение (Ctrl+C или правая кнопка мыши) либо текст страницы",
           [this] { reader->copy(); });
    button(line, "search", "Поиск по тексту (Ctrl+F)", [this] { searchPanel(!searchBox->isVisible()); });
    readingButton = button(line, "book-open", "Режим чтения", [this] { toggleReading(); });
    fullscreen = button(line, "expand", "Полный экран (F11)", [this] { fullscreenMode(!isFullScreen()); });
    tools->hide();
}
void Window::buildSearch(QVBoxLayout *box) {
    auto fields = bar(box, "searchBox");
    searchBox = fields->parentWidget();
    search->setPlaceholderText("Найти в документе");
    fields->addWidget(search, 1);
    matches = label("");
    fields->addWidget(matches);
    auto next = [this] { reader->find(search->text()); };
    connect(search, &QLineEdit::returnPressed, this, next);
    connect(search, &QLineEdit::textEdited, this, [this] { reader->find({}); });
    button(fields, "chevron-up", "Назад", [this] { reader->find(search->text(), -1); });
    button(fields, "chevron-down", "Далее", next);
    button(fields, "x", "Закрыть поиск", [this] { searchPanel(false); });
    searchBox->hide();
    notice = label("", "notice");
    notice->setWordWrap(true);
    box->addWidget(notice);
    notice->hide();
}
void Window::buildBody(QVBoxLayout *box) {
    box->addWidget(central, 1);
    landing = new QWidget;
    landing->setObjectName("landing");
    central->addWidget(landing);
    auto layout = new QVBoxLayout(landing);
    layout->setSpacing(14);
    layout->addStretch();
    picture = label("");
    picture->setPixmap(windowIcon().pixmap(82));
    layout->addWidget(picture, 0, Qt::AlignCenter);
    heading = label("Откройте документ", "heading");
    layout->addWidget(heading, 0, Qt::AlignCenter);
    hint = hintLabel("Перетащите файл Word или Excel в окно Red");
    hint->setAlignment(Qt::AlignCenter);
    hint->setMaximumWidth(590);
    layout->addWidget(hint, 0, Qt::AlignCenter);
    progress->setRange(0, 0);
    progress->setTextVisible(false);
    progress->setFixedSize(250, 4);
    progress->hide();
    layout->addWidget(progress, 0, Qt::AlignCenter);
    choose = new QPushButton(icon("folder-open", "#ffffff"), "  Выбрать файл");
    choose->setIconSize(QSize(18, 18));
    choose->setObjectName("primary");
    layout->addWidget(choose, 0, Qt::AlignCenter);
    connect(choose, &QPushButton::clicked, this, [this] { select(); });
    layout->addStretch();
    auto formats = label("DOCX   •   XLSX   •   DOC   •   XLS   •   DOCM   •   DOTX   •   DOTM", "sub");
    layout->addWidget(formats, 0, Qt::AlignCenter);
    layout->addSpacing(13);
    book = new QWidget;
    central->addWidget(book);
    auto body = new QHBoxLayout(book);
    body->setContentsMargins(0, 0, 0, 0);
    body->setSpacing(0);
    body->addWidget(reader->navigation);
    body->addWidget(reader, 1);
    auto line = bar(box, "footer", 3);
    footer = line->parentWidget();
    status = label("");
    line->addWidget(status, 1);
    button(line, "refresh-cw", "Пересоздать PDF (F5)", [this] { open(input, false, true); });
    footer->hide();
}
void Window::fullscreenMode(bool enabled) {
    if (enabled)
        showFullScreen();
    else
        showNormal();
    fullscreen->setIcon(icon(enabled ? "shrink" : "expand"));
}
void Window::searchPanel(bool visible) {
    if (central->currentWidget() != book)
        return;
    if (visible && layoutMode == Layout::Compact)
        floatPanels(false);
    searchBox->setVisible(visible);
    positionPanels();
    if (visible) {
        search->setFocus();
        search->selectAll();
    } else {
        reader->find({});
        reader->setFocus();
    }
}
void Window::select() {
    QStringList masks;
    for (auto ext : extensions())
        masks << "*." + ext << "*." + ext.toUpper();
    auto name = QFileDialog::getOpenFileName(this, "Открыть документ", QFileInfo(input).absolutePath(),
                                             "Word и Excel (" + masks.join(' ') + ");;Все файлы (*)");
    if (!name.isEmpty())
        open(name);
}
void Window::dragEnterEvent(QDragEnterEvent *e) {
    auto urls = e->mimeData()->urls();
    if (urls.size() == 1 && urls.first().isLocalFile())
        e->acceptProposedAction();
}
void Window::dropEvent(QDropEvent *e) {
    auto urls = e->mimeData()->urls();
    if (urls.size() == 1 && urls.first().isLocalFile()) {
        open(urls.first().toLocalFile());
        e->acceptProposedAction();
    }
}
void Window::saveAs() {
    if (result.pdf.isEmpty())
        return;
    QFileDialog dlg(this, "Сохранить PDF как", QFileInfo(input).absolutePath(), "PDF (*.pdf)");
    dlg.setDefaultSuffix("pdf");
    dlg.setAcceptMode(QFileDialog::AcceptSave);
    dlg.selectFile(QFileInfo(input).completeBaseName() + ".pdf");
    if (dlg.exec() != QDialog::Accepted)
        return;
    auto dest = dlg.selectedFiles().first();
    if (!dest.endsWith(".pdf", Qt::CaseInsensitive) || QFileInfo(input) == QFileInfo(dest) ||
        QFileInfo(dest).isSymLink() || !writePrivate(dest, result.pdf))
        QMessageBox::warning(this, "Red", "Не удалось записать PDF. Выберите другой путь и расширение .pdf.");
    else {
        message("PDF сохранён");
    }
}

void Window::settings() {
    if (!preferences->isEnabled())
        return;
    QDialog dlg(this);
    dlg.setWindowTitle("Настройки Red");
    dlg.resize(570, 475);
    auto main = new QVBoxLayout(&dlg);
    main->setContentsMargins(20, 18, 20, 16);
    main->setSpacing(15);
    auto tabs = new QTabWidget;
    main->addWidget(tabs);
    auto tab = [tabs](QString name) {
        auto pane = new QWidget;
        auto layout = new QVBoxLayout(pane);
        layout->setContentsMargins(20, 17, 20, 17);
        layout->setSpacing(10);
        tabs->addTab(pane, name);
        return layout;
    };
    auto display = tab("Просмотр");
    display->addWidget(label("Масштаб при открытии", "section"));
    auto scaleRow = new QHBoxLayout;
    auto zoomType = new QComboBox;
    zoomType->setObjectName("zoomType");
    zoomType->addItems({"Заданный масштаб", "По ширине", "Страница целиком"});
    zoomType->setCurrentIndex(view.zoom > 0 ? 0 : -view.zoom + 1);
    auto percent = new QSpinBox;
    percent->setObjectName("initialZoom");
    percent->setRange(15, 400);
    percent->setSuffix(" %");
    percent->setSingleStep(5);
    percent->setValue(view.zoom > 0 ? view.zoom : 100);
    percent->setFixedWidth(108);
    percent->setEnabled(!zoomType->currentIndex());
    connect(zoomType, QOverload<int>::of(&QComboBox::currentIndexChanged), &dlg,
            [percent](int index) { percent->setEnabled(!index); });
    scaleRow->addWidget(zoomType, 1);
    scaleRow->addWidget(percent);
    display->addLayout(scaleRow);
    display->addSpacing(7);
    display->addWidget(label("Режим по умолчанию", "section"));
    auto modes = new QButtonGroup(&dlg);
    auto modeRow = new QHBoxLayout;
    const QStringList names = {"Стандартный", "Компактный", "Чтение"};
    const QStringList images = {"panel-top", "panel-top-dashed", "book-open"};
    for (int i = 0; i < names.size(); ++i) {
        auto choice = new QPushButton(icon(images[i]), " " + names[i]);
        choice->setCheckable(true);
        choice->setObjectName("mode" + QString::number(i));
        choice->setProperty("layoutChoice", true);
        choice->setChecked(int(view.layout) == i);
        modes->addButton(choice, i);
        modeRow->addWidget(choice, 1);
    }
    display->addLayout(modeRow);
    auto details = hintLabel("");
    const QStringList hints = {
        "Панели управления всегда видны. Миниатюры можно скрыть кнопкой слева.",
        "Наведите указатель на верхний край страницы или нажмите стрелку, чтобы закрепить панель.",
        "Виден только документ. Для выхода нажмите назначенную клавишу или Esc. Открыть настройки — Ctrl+,"};
    details->setMinimumHeight(37);
    details->setText(hints[int(view.layout)]);
    connect(modes, &QButtonGroup::idClicked, &dlg, [=](int id) { details->setText(hints[id]); });
    display->addWidget(details);
    display->addSpacing(6);
    display->addWidget(label("Клавиша режима чтения", "section"));
    auto keys = new QHBoxLayout;
    auto key = new QKeySequenceEdit(view.key);
    key->setObjectName("readingKey");
    auto reset = new QPushButton("Вернуть F8");
    connect(reset, &QPushButton::clicked, &dlg, [key] { key->setKeySequence(Qt::Key_F8); });
    keys->addWidget(key, 1);
    keys->addWidget(reset);
    display->addLayout(keys);
    display->addWidget(hintLabel(
        "Нажмите в поле и введите одну клавишу или сочетание. Повторное нажатие вернёт предыдущий режим."));
    display->addStretch();
    auto box = tab("Открытие и PDF");
    box->addWidget(label("Где открывать документ", "section"));
    auto picker = new QComboBox;
    picker->addItems({"В Red", "В системной программе для PDF", "В выбранной программе…"});
    picker->setCurrentIndex(int(options.destination));
    box->addWidget(picker);
    auto custom = new QWidget;
    auto row = new QHBoxLayout(custom);
    row->setContentsMargins(0, 0, 0, 0);
    auto path = new QLineEdit(options.program);
    path->setPlaceholderText("/usr/bin/…");
    row->addWidget(path, 1);
    auto browse = new QPushButton("Обзор…");
    row->addWidget(browse);
    box->addWidget(custom);
    custom->setVisible(picker->currentIndex() == 2);
    connect(picker, QOverload<int>::of(&QComboBox::currentIndexChanged), &dlg,
            [=](int n) { custom->setVisible(n == 2); });
    connect(browse, &QPushButton::clicked, &dlg, [&] {
        auto exe = QFileDialog::getOpenFileName(&dlg, "Выберите программу для просмотра PDF", "/usr/bin");
        if (!exe.isEmpty())
            path->setText(exe);
    });
    box->addSpacing(4);
    box->addWidget(label("Хранение", "section"));
    auto memory = new QCheckBox("Без сохранения PDF");
    memory->setObjectName("memoryOnly");
    memory->setChecked(!options.useCache);
    box->addWidget(memory);
    auto explain = hintLabel("В Red результат остаётся в памяти. Для Excel, импорта и внешних программ "
                             "создаются временные файлы с автоматическим удалением.");
    box->addWidget(explain);
    auto disk = hintLabel("Если отключить этот режим, Red будет хранить PDF в личном кеше до 7 дней, не "
                          "более 256 МиБ. Кеш не зашифрован и очищается при обращении.");
    box->addWidget(disk);
    auto clear = new QPushButton(icon("trash-2"), "  Очистить кеш PDF");
    box->addWidget(clear, 0, Qt::AlignLeft);
    connect(clear, &QPushButton::clicked, &dlg, [=] {
        clearCache();
        clear->setText(" Кеш очищен");
    });
    box->addSpacing(4);
    box->addStretch();
    box = tab("Совместимость");
    box->addWidget(label("Импорт и вёрстка", "section"));
    auto word = new QCheckBox("Использовать LibreOffice для DOCX и DOC");
    word->setChecked(options.compatibleWord);
    auto trust = new QCheckBox("Разрешать импорт DOC и XLS без запроса");
    trust->setChecked(options.legacyTrusted);
    box->addWidget(word);
    box->addWidget(trust);
    box->addWidget(hintLabel("Режим LibreOffice и старые форматы предназначены для доверенных файлов. Для "
                             "XLSX ядро всегда использует LibreOffice."));
    auto buttons = new QDialogButtonBox(QDialogButtonBox::Save | QDialogButtonBox::Cancel);
    buttons->button(QDialogButtonBox::Save)->setObjectName("primary");
    box->addStretch();
    main->addWidget(buttons);
    connect(buttons, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
    connect(buttons, &QDialogButtonBox::accepted, &dlg, [&] {
        if (!ViewPrefs::valid(key->keySequence())) {
            tabs->setCurrentIndex(0);
            QMessageBox::warning(&dlg, "Red",
                                 "Выберите одну свободную клавишу или сочетание. Например, F8 или Ctrl+R.");
            key->setFocus();
            return;
        }
        if (picker->currentIndex() == 2 && !validProgram(path->text())) {
            tabs->setCurrentIndex(1);
            QMessageBox::warning(&dlg, "Red", "Выберите исполняемый файл другой программы для PDF.");
            return;
        }
        dlg.accept();
    });
    if (dlg.exec() != QDialog::Accepted)
        return;
    bool rerender = options.compatibleWord != word->isChecked();
    bool remove = options.useCache && memory->isChecked();
    options = {Destination(picker->currentIndex()), path->text(), !memory->isChecked(), word->isChecked(),
               trust->isChecked()};
    options.save();
    const auto oldView = view;
    view = {zoomType->currentIndex() ? 1 - zoomType->currentIndex() : percent->value(),
            Layout(modes->checkedId()), key->keySequence()};
    view.save();
    updateKey();
    if (central->currentWidget() == book) {
        if (view.layout != oldView.layout) {
            previousMode = layoutMode == Layout::Compact ? Layout::Compact : Layout::Standard;
            applyLayout(view.layout);
        }
        if (view.zoom != oldView.zoom)
            reader->setZoom(view.zoom);
    }
    if (remove)
        clearCache();
    if (central->currentWidget() == book && rerender &&
        (input.endsWith(".docx", Qt::CaseInsensitive) || input.endsWith(".doc", Qt::CaseInsensitive)))
        open(input, false, true);
    else {
        message("Настройки сохранены");
    }
}

void Window::showError(QString message) {
    show();
    progress->hide();
    choose->show();
    heading->setText("Не удалось открыть документ");
    hint->setText(message);
    picture->setPixmap(icon("circle-alert", "#c42940").pixmap(64));
    subtitle->setText("Ошибка открытия");
}

void Window::open(QString name, bool startup, bool refresh) {
    auto requested = options;
    if (legacy(name) && !requested.legacyTrusted) {
        if (!isVisible())
            show();
        if (QMessageBox::question(this, "Открыть старый формат?",
                                  "Red импортирует копию через LibreOffice. Продолжайте только для документа "
                                  "из доверенного источника.",
                                  QMessageBox::Open | QMessageBox::Cancel,
                                  QMessageBox::Cancel) != QMessageBox::Open)
            return;
        requested.legacyTrusted = true;
    }
    input = QFileInfo(name).absoluteFilePath();
    int id = ++serial;
    startupExternal = startup && requested.destination != Destination::Internal;
    preferences->setEnabled(false);
    toast->hide();
    reader->showPdf({});
    result = {};
    central->setCurrentWidget(landing);
    applyLayout(Layout::Standard);
    search->clear();
    searchBox->hide();
    notice->hide();
    tools->hide();
    footer->hide();
    save->setEnabled(false);
    external->setEnabled(false);
    title->setText(QFileInfo(input).fileName());
    title->setToolTip(input);
    setWindowTitle(title->text() + " — Red");
    subtitle->setText("Подготовка к чтению");
    heading->setText("Открываем документ");
    hint->setText("Подготовка PDF в Rusty Office");
    picture->setPixmap(windowIcon().pixmap(76));
    choose->hide();
    progress->show();
    if (!startupExternal)
        show();
    else
        QTimer::singleShot(600, this, [this, id] {
            if (id == serial && startupExternal && result.pdf.isEmpty())
                show();
        });
    auto job = new QFutureWatcher<Loaded>(this);
    connect(job, &QFutureWatcher<Loaded>::finished, this, [this, job, id, requested] {
        job->deleteLater();
        if (id != serial)
            return;
        preferences->setEnabled(true);
        auto loaded = job->result();
        result = loaded.result;
        if (!result.error.isEmpty()) {
            startupExternal = false;
            result.pdf.clear();
            showError(result.error);
            return;
        }
        if (requested.destination != Destination::Internal) {
            auto error = handoff(requested, result.pdf);
            if (error.isEmpty()) {
                if (startupExternal) {
                    startupExternal = false;
                    result.pdf.clear();
                    hide();
                    return;
                }
                central->setCurrentWidget(landing);
                progress->hide();
                choose->show();
                heading->setText("Документ передан для просмотра");
                hint->setText("Вы можете открыть другой файл или изменить настройки.");
                subtitle->setText("Внешняя программа");
                save->setEnabled(true);
                return;
            }
            notice->setText(error);
            notice->show();
        }
        startupExternal = false;
        if (!loaded.pdf) {
            // Only pay for the built-in reader if the external program failed to launch.
            try {
                loaded.pdf = Pdf::load(result.pdf);
            } catch (const QString &error) {
                showError(error);
                return;
            }
        }
        showPdf(loaded.pdf);
    });
    // This single worker owns Rust handles and performs PDF validation.
    // The paint thread only receives immutable geometry and finished images.
    auto source = input;
    job->setFuture(QtConcurrent::run(&conversionThread, [source, requested, refresh] {
        Loaded value;
        value.result = convert(source, requested, refresh);
        if (requested.destination == Destination::Internal && value.result.error.isEmpty()) {
            try {
                value.pdf = Pdf::load(value.result.pdf);
            } catch (const QString &error) {
                value.result.error = error;
            }
        }
        return value;
    }));
}

void Window::showPdf(PdfPtr data) {
    auto ext = QFileInfo(input).suffix().toUpper();
    QString kind = ext.startsWith("X") ? "Excel" : "Word";
    subtitle->setText(QString("%1   ·   %2   ·   Только чтение").arg(kind, ext));
    save->setEnabled(true);
    external->setEnabled(true);
    int count = data->sizes.size();
    central->setCurrentWidget(book);
    previousMode = view.layout == Layout::Compact ? Layout::Compact : Layout::Standard;
    applyLayout(view.layout);
    reader->setZoom(view.zoom);
    show();
    number->setRange(1, count);
    pages->setText("из " + QString::number(count));
    auto route = result.office ? "LibreOffice" : "Rusty Office";
    status->setText(
        QString("%1    ·    %2    ·    %3 мс")
            .arg(route, result.cached ? (options.useCache ? "Из кеша" : "Из памяти") : "PDF готов")
            .arg(result.milliseconds));
    reader->showPdf(std::move(data));
    reader->setFocus();
    if (layoutMode == Layout::Reading)
        message("Режим чтения    ·    Выход — " + view.key.toString(QKeySequence::NativeText) + " или Esc");
    emit ready();
}
} // namespace Red
