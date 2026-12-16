#include "window.h"
#include <QtConcurrent>
#include "theme.h"

namespace Red {
namespace {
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
    app.setApplicationVersion("0.6.0");
    app.setWindowIcon(QIcon(":/red/red.svg"));
    initTheme(app);
    auto tr = new QTranslator(&app);
    if (tr->load("qtbase_ru", QLibraryInfo::location(QLibraryInfo::TranslationsPath)))
        app.installTranslator(tr);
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
    updateOcr();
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
    connect(quickView, &QuickView::copied, this, [this] { message("Текст скопирован", true); });
    connect(quickView, &QuickView::feedback, this, [this](QString value) { message(value); });
    connect(quickView, &QuickView::searchStatus, matches, &QLabel::setText);
    connect(quickView, &QuickView::zoomChanged, this,
            [this](int value) { zoom->setText(QString::number(value) + " %"); });
    shortcut(Qt::Key_F6, [this] { changeView(); });
    shortcut(QKeySequence::Print, [this] { printFiles(); });
    shortcut(QKeySequence("Ctrl+Shift+P"), [this] { printFiles({}, true); });
    shortcut(QKeySequence::Open, [this] { select(); });
    shortcut(QKeySequence::Save, [this] { saveAs(); });
    shortcut(QKeySequence::Find, [this] { searchPanel(true); });
    shortcut(QKeySequence("Ctrl+G"), [this] {
        if (central->currentWidget() != book)
            return;
        if (result.preview) {
            quickView->goTo();
            return;
        }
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
    shortcut(QKeySequence("Ctrl+0"), [this] { zoomBy(0); });
    shortcut(QKeySequence("Ctrl++"), [this] { zoomBy(1); });
    shortcut(QKeySequence("Ctrl+="), [this] { zoomBy(1); });
    shortcut(QKeySequence("Ctrl+-"), [this] { zoomBy(-1); });
    shortcut(Qt::Key_F5, [this] {
        if (!input.isEmpty())
            open(input, false, true,
                 central->currentWidget() == book ? (result.preview ? Action::Quick : Action::Print)
                                                  : Action::Auto);
    });
    shortcut(Qt::Key_F11, [this] { fullscreenMode(!isFullScreen()); });
    shortcut(Qt::Key_Escape, [this] {
        if (searchBox->isVisible())
            searchPanel(false);
        else if (layoutMode == Layout::Reading)
            toggleReading();
        else if (layoutMode == Layout::Compact && panels->isVisible())
            floatPanels(false);
        else if (result.preview && !isFullScreen())
            quickView->clearSelection();
        else if (reader->hasSelection() || reader->hasOcrArea())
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
    auto line = bar(box, "header", 5);
    header = line->parentWidget();
    auto logo = label("");
    logo->setPixmap(windowIcon().pixmap(35));
    line->addWidget(logo);
    line->addWidget(label("Red", "name"));
    separator(line);
    auto names = new QVBoxLayout;
    names->setSpacing(1);
    title = label("Просмотр документов", "title");
    title->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    subtitle = label("Word, Excel и PDF", "sub");
    names->addWidget(title);
    names->addWidget(subtitle);
    line->addLayout(names, 1);
    button(line, "folder-open", "Открыть файл (Ctrl+O)", [this] { select(); }, false, "Открыть");
    printButton = button(
        line, "printer", "Печать (Ctrl+P) · Выбрать несколько файлов (Ctrl+Shift+P)",
        [this] { printFiles(); }, false, "Печать");
    printButton->setObjectName("printButton");
    save = button(
        line, "file-down", "Сохранить PDF как… (Ctrl+S)", [this] { saveAs(); }, false, "Сохранить PDF");
    save->setEnabled(false);
    external = button(line, "external-link", "Открыть во внешней программе", [this] { send(); });
    external->setEnabled(false);
    separator(line);
    preferences = button(line, "settings", "Настройки (Ctrl+,)", [this] { settings(); });
}
void Window::buildTools(QVBoxLayout *box) {
    auto line = bar(box, "tools", 2);
    tools = line->parentWidget();
    pageTools = new QWidget;
    auto nav = new QHBoxLayout(pageTools);
    nav->setContentsMargins(0, 0, 0, 0);
    nav->setSpacing(5);
    line->addWidget(pageTools);
    sidebar = button(
        nav, "panel-left", "Миниатюры",
        [this] {
            reader->navigation->setVisible(sidebar->isChecked());
            QSettings().setValue(layoutMode == Layout::Compact ? "compactSidebar" : "sidebar",
                                 sidebar->isChecked());
            focusView();
        },
        true);
    separator(nav);
    button(nav, "chevron-up", "Предыдущая страница", [this] { reader->goTo(reader->currentPage() - 1); });
    number->setButtonSymbols(QAbstractSpinBox::NoButtons);
    number->setAlignment(Qt::AlignCenter);
    number->setKeyboardTracking(false);
    number->setFixedWidth(58);
    number->setToolTip("Перейти на страницу (Ctrl+G)");
    connect(number, QOverload<int>::of(&QSpinBox::valueChanged), this,
            [this](int n) { reader->goTo(n - 1); });
    connect(number, &QSpinBox::editingFinished, this, [this] { focusView(); });
    nav->addWidget(number);
    pages = label("из 1");
    nav->addWidget(pages);
    button(nav, "chevron-down", "Следующая страница", [this] { reader->goTo(reader->currentPage() + 1); });
    line->addStretch();
    button(line, "minus", "Уменьшить", [this] { zoomBy(-1); });
    zoom = button(line, "plus", "Вернуть 100 %", [this] { zoomBy(0); });
    zoom->setToolButtonStyle(Qt::ToolButtonTextOnly);
    zoom->setText("100 %");
    zoom->setFixedWidth(66);
    button(line, "plus", "Увеличить", [this] { zoomBy(1); });
    separator(line);
    width = button(line, "move-horizontal", "По ширине", [this] { reader->setMode(Reader::Width); }, true);
    whole = button(line, "scan", "Страница целиком", [this] { reader->setMode(Reader::Whole); }, true);
    line->addStretch();
    button(line, "search", "Поиск по тексту (Ctrl+F)", [this] { searchPanel(!searchBox->isVisible()); });
    ocrButton = button(
        line, "scan-text", "Распознавание текста (OCR)",
        [this] {
            view.ocr = ocrButton->isChecked();
            QSettings().setValue("view/ocr", view.ocr);
            updateOcr();
            message(view.ocr ? "OCR включён. Обведите текст на изображении." : "OCR выключен");
            focusView();
        },
        true);
    ocrButton->setObjectName("ocrButton");
    readingButton = button(line, "book-open", "Режим чтения", [this] { toggleReading(); });
    fullscreen = button(line, "expand", "Полный экран (F11)", [this] { fullscreenMode(!isFullScreen()); });
    tools->hide();
}
void Window::updateOcr() {
    reader->setOcrEnabled(view.ocr);
    const bool paged = !result.preview;
    ocrButton->setChecked(view.ocr && paged);
    ocrButton->setEnabled(paged);
    ocrButton->setToolTip(!paged     ? "OCR доступен только в постраничном просмотре"
                          : view.ocr ? "Выключить распознавание текста (OCR)"
                                     : "Включить распознавание текста (OCR)");
}
void Window::buildSearch(QVBoxLayout *box) {
    auto fields = bar(box, "searchBox");
    searchBox = fields->parentWidget();
    search->setPlaceholderText("Найти в документе");
    fields->addWidget(search, 1);
    matches = label("");
    fields->addWidget(matches);
    auto next = [this] { findText(search->text()); };
    connect(search, &QLineEdit::returnPressed, this, next);
    connect(search, &QLineEdit::textEdited, this, [this] { findText({}); });
    button(fields, "chevron-up", "Назад", [this] { findText(search->text(), -1); });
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
    hint = hintLabel("Перетащите документ в окно Red");
    hint->setAlignment(Qt::AlignCenter);
    layout->addWidget(hint);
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
    retry = new QPushButton;
    retry->hide();
    connect(retry, &QPushButton::clicked, this, [this] { changeView(); });
    layout->insertWidget(layout->count() - 1, retry, 0, Qt::AlignCenter);
    formatNote = label("", "sub");
    formatNote->setWordWrap(true);
    formatNote->setAlignment(Qt::AlignCenter);
    updateFormatNote();
    layout->addWidget(formatNote);
    layout->addSpacing(13);
    book = new QWidget;
    central->addWidget(book);
    auto body = new QHBoxLayout(book);
    body->setContentsMargins(0, 0, 0, 0);
    body->setSpacing(0);
    body->addWidget(reader->navigation);
    body->addWidget(reader, 1);
    body->addWidget(quickView, 1);
    quickView->hide();
    auto line = bar(box, "footer", 1);
    footer = line->parentWidget();
    status = label("");
    line->addWidget(status, 1);
    auto refresh = button(line, "refresh-cw", "Обновить (F5)", [this] {
        open(input, false, true, result.preview ? Action::Quick : Action::Print);
    });
    refresh->setIconSize(QSize(16, 16));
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
        findText({});
        focusView();
    }
}
void Window::select() {
    auto name = QFileDialog::getOpenFileName(this, "Открыть документ", QFileInfo(input).absolutePath(),
                                             filters(options.enabled).join(";;"));
    if (!name.isEmpty())
        open(name);
}
static QStringList allowedDrop(const QMimeData *data, const Options &options) {
    QStringList names;
    for (const auto &url : data->urls()) {
        auto name = url.toLocalFile();
        auto type = formatOf(name);
        if (!url.isLocalFile() || !type || !options.enabled.contains(type->ext))
            return {};
        names << name;
    }
    return names;
}
void Window::dragEnterEvent(QDragEnterEvent *e) {
    if (!allowedDrop(e->mimeData(), options).isEmpty())
        e->acceptProposedAction();
}
void Window::dropEvent(QDropEvent *e) {
    auto names = allowedDrop(e->mimeData(), options);
    if (names.isEmpty())
        return;
    e->acceptProposedAction();
    if (names.size() == 1)
        open(names.first());
    else
        QTimer::singleShot(0, this, [this, names] { printFiles(names); });
}
static bool copyDirect(const QString &source, const QString &dest) {
    QFile file(source);
    QSaveFile out(dest);
    if (!file.open(QIODevice::ReadOnly) || !out.open(QIODevice::WriteOnly) ||
        !out.setPermissions(QFile::ReadOwner | QFile::WriteOwner))
        return false;
    while (!file.atEnd()) {
        auto chunk = file.read(1 << 20);
        if (chunk.isEmpty() || out.write(chunk) != chunk.size())
            return false;
    }
    return file.error() == QFile::NoError && out.commit();
}
void Window::send() {
    if (!external->isEnabled())
        return;
    if (result.preview) {
        open(input, false, false, Action::Send);
        return;
    }
    auto target = options;
    if (target.destination == Destination::Internal)
        target.destination = Destination::System;
    if (!result.directFile.isEmpty()) {
        bool ok = target.destination == Destination::System
                      ? QDesktopServices::openUrl(QUrl::fromLocalFile(result.directFile))
                      : (validProgram(target.program) &&
                         QProcess::startDetached(target.program, QStringList{result.directFile}));
        if (!ok)
            message("Внешняя программа недоступна");
        return;
    }
    auto error = handoff(target, result.pdf);
    if (!error.isEmpty())
        message(error);
}
void Window::updateFormatNote() {
    QStringList ext;
    for (const auto &type : formats())
        if (options.enabled.contains(type.ext))
            ext << type.ext.toUpper();
    formatNote->setText(ext.join("   ·   "));
    formatNote->setToolTip("Настройки → Форматы");
}
void Window::changeView() {
    const auto type = formatOf(input);
    if (!type || type->direct() || type->quickOnly() || !preferences->isEnabled() ||
        (central->currentWidget() != book && !retry->isVisible()))
        return;
    open(input, false, false, lastQuick ? Action::Print : Action::Quick);
}
void Window::focusView() {
    if (result.preview)
        quickView->setFocus();
    else
        reader->setFocus();
}
void Window::zoomBy(int steps) {
    if (result.preview) {
        if (steps)
            quickView->zoomBy(steps);
        else
            quickView->setZoom(100);
    } else if (steps)
        reader->zoomBy(steps);
    else
        reader->actualSize();
}
void Window::findText(const QString &text, int direction) {
    if (result.preview)
        quickView->find(text, direction);
    else
        reader->find(text, direction);
}
void Window::saveAs() {
    if (result.preview && save->isEnabled()) {
        open(input, false, false, Action::Save);
        return;
    }
    if (!save->isEnabled())
        return;
    QFileDialog dlg(this, "Сохранить PDF как", QFileInfo(input).absolutePath(), "PDF (*.pdf)");
    dlg.setDefaultSuffix("pdf");
    dlg.setAcceptMode(QFileDialog::AcceptSave);
    dlg.selectFile(QFileInfo(input).completeBaseName() +
                   (result.directFile.isEmpty() ? ".pdf" : " — копия.pdf"));
    if (dlg.exec() != QDialog::Accepted)
        return;
    auto dest = dlg.selectedFiles().first();
    if (!dest.endsWith(".pdf", Qt::CaseInsensitive) || QFileInfo(input) == QFileInfo(dest) ||
        QFileInfo(dest).isSymLink() ||
        !(result.directFile.isEmpty() ? writePrivate(dest, result.pdf) : copyDirect(result.directFile, dest)))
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
    // Keep PDF, Word and Excel together when there is room for all eleven rows.
    dlg.resize(685, qBound(568, screen()->availableGeometry().height() - 60, 670));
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
    auto themeRow = new QHBoxLayout;
    themeRow->addWidget(label("Тема оформления", "section"));
    auto theme = new QComboBox;
    theme->setObjectName("theme");
    theme->setAccessibleName("Тема оформления");
    theme->addItems({"Системная", "Светлая", "Тёмная"});
    const auto oldTheme = preferredTheme();
    theme->setCurrentIndex(int(oldTheme));
    theme->setMinimumWidth(210);
    themeRow->addStretch();
    themeRow->addWidget(theme);
    display->addLayout(themeRow);
    connect(theme, QOverload<int>::of(&QComboBox::currentIndexChanged), &dlg,
            [](int index) { applyTheme(Theme(index)); });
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
    auto formatPage = tab("Форматы");
    auto list = new QTableWidget(formats().size(), 3);
    list->setObjectName("types");
    list->setHorizontalHeaderLabels({"Формат", "Открывать", "Быстрый вид"});
    list->verticalHeader()->hide();
    list->horizontalHeader()->setSectionResizeMode(0, QHeaderView::Stretch);
    list->setColumnWidth(1, 108);
    list->setColumnWidth(2, 135);
    list->setEditTriggers(QAbstractItemView::NoEditTriggers);
    list->setSelectionMode(QAbstractItemView::NoSelection);
    list->setAlternatingRowColors(true);
    list->setShowGrid(false);
    list->setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
    list->verticalHeader()->setDefaultSectionSize(34);
    formatPage->addWidget(label("Какие файлы открывать в Red", "section"));
    formatPage->addWidget(list, 1);
    QVector<QCheckBox *> allowed, fast;
    for (int i = 0; i < formats().size(); ++i) {
        const auto &type = formats().at(i);
        list->setItem(i, 0,
                      new QTableWidgetItem("  " + type.ext.toUpper() + "   ·   " +
                                           (type.route == Route::Pdf ? QString("Документ") : type.label)));
        auto check = [&](int column, QString name, bool checked) {
            auto item = new QWidget;
            auto layout = new QHBoxLayout(item);
            layout->setContentsMargins(0, 0, 0, 0);
            auto toggle = new QCheckBox;
            toggle->setAccessibleName(list->horizontalHeaderItem(column)->text() + " " + type.ext.toUpper());
            toggle->setObjectName(name + type.ext);
            toggle->setChecked(checked);
            layout->addWidget(toggle, 0, Qt::AlignCenter);
            list->setCellWidget(i, column, item);
            return toggle;
        };
        auto allow = check(1, "allow-", options.enabled.contains(type.ext));
        allowed << allow;
        if (type.direct() || type.quickOnly()) {
            auto fixed = new QTableWidgetItem(type.direct() ? "Напрямую" : "Всегда");
            fixed->setTextAlignment(Qt::AlignCenter);
            list->setItem(i, 2, fixed);
            fast << nullptr;
        } else {
            auto toggle = check(2, "fast-", options.quick.contains(type.ext));
            toggle->setEnabled(allow->isChecked());
            connect(allow, &QCheckBox::toggled, toggle, &QCheckBox::setEnabled);
            fast << toggle;
        }
    }
    auto formatButtons = new QHBoxLayout;
    auto all = new QPushButton("Разрешить все");
    auto standard = new QPushButton("По умолчанию");
    standard->setObjectName("resetFormats");
    formatButtons->addWidget(all);
    formatButtons->addWidget(standard);
    formatButtons->addStretch();
    formatPage->addLayout(formatButtons);
    connect(all, &QPushButton::clicked, &dlg, [=] {
        for (auto toggle : allowed)
            toggle->setChecked(true);
    });
    connect(standard, &QPushButton::clicked, &dlg, [=] {
        for (int i = 0; i < allowed.size(); ++i) {
            allowed[i]->setChecked(formats()[i].enabled);
            if (fast[i])
                fast[i]->setChecked(formats()[i].quick);
        }
    });
    formatPage->addWidget(hintLabel("Быстрый вид в Red показывает текст или ячейки без PDF. Для проверки "
                                    "оформления переключитесь на печатный вид клавишей F6."));
    auto box = tab("Открытие и PDF");
    box->addWidget(label("Где открывать документ", "section"));
    auto picker = new QComboBox;
    picker->addItems({"В Red", "В системной программе для PDF", "В выбранной программе…"});
    picker->setCurrentIndex(int(options.destination));
    box->addWidget(picker);
    box->addWidget(
        hintLabel("Внешним программам передаётся PDF. Готовые PDF и DjVu открываются напрямую в Red."));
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
    box->addWidget(word);
    auto skip = new QCheckBox("Открывать документы без предупреждения");
    skip->setObjectName("skipOpenWarnings");
    skip->setChecked(options.skipWarnings);
    box->addWidget(skip);
    auto skipOffice = new QCheckBox("Не спрашивать перед обработкой в LibreOffice");
    skipOffice->setObjectName("skipOfficeWarning");
    skipOffice->setChecked(options.skipOfficeWarning);
    skipOffice->setEnabled(!skip->isChecked());
    connect(skip, &QCheckBox::toggled, skipOffice, &QCheckBox::setDisabled);
    box->addWidget(skipOffice);
    // Keep older DOC/XLS consent scoped to those two formats until the user changes it.
    auto trust = new QCheckBox("Не спрашивать только для DOC и XLS");
    trust->setChecked(options.legacyTrusted);
    trust->setEnabled(!skip->isChecked());
    connect(skip, &QCheckBox::toggled, trust, &QCheckBox::setDisabled);
    box->addWidget(trust);
    trust->setVisible(options.legacyTrusted);
    box->addWidget(hintLabel("Red использует LibreOffice на этом компьютере. Отключайте предупреждение, "
                             "только если доверяете источникам документов."));
    box->addSpacing(8);
    box->addWidget(label("Распознавание текста", "section"));
    auto ocr = new QCheckBox("Распознавать текст при выделении на изображении (OCR, демо)");
    ocr->setObjectName("ocrOnSelection");
    ocr->setChecked(view.ocr);
    box->addWidget(ocr);
    box->addWidget(hintLabel("В печатном виде, PDF или DjVu обведите текст левой кнопкой мыши. "
                             "Red распознает русский и английский текст на этом компьютере. "
                             "Проверьте результат перед копированием. Для перемещения страницы "
                             "используйте среднюю кнопку мыши."));
    auto buttons = new QDialogButtonBox(QDialogButtonBox::Save | QDialogButtonBox::Cancel);
    buttons->button(QDialogButtonBox::Save)->setObjectName("primary");
    box->addStretch();
    main->addWidget(buttons);
    connect(buttons, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
    connect(buttons, &QDialogButtonBox::accepted, &dlg, [&] {
        if (std::none_of(allowed.cbegin(), allowed.cend(), [](QCheckBox *c) { return c->isChecked(); })) {
            tabs->setCurrentIndex(1);
            QMessageBox::warning(&dlg, "Red", "Разрешите хотя бы один формат.");
            return;
        }
        if (!ViewPrefs::valid(key->keySequence())) {
            tabs->setCurrentIndex(0);
            QMessageBox::warning(&dlg, "Red",
                                 "Выберите одну свободную клавишу или сочетание. Например, F8 или Ctrl+R.");
            key->setFocus();
            return;
        }
        if (picker->currentIndex() == 2 && !validProgram(path->text())) {
            tabs->setCurrentIndex(2);
            QMessageBox::warning(&dlg, "Red", "Выберите исполняемый файл другой программы для PDF.");
            return;
        }
        dlg.accept();
    });
    if (dlg.exec() != QDialog::Accepted) {
        if (theme->currentIndex() != int(oldTheme))
            applyTheme(oldTheme);
        return;
    }
    QSettings().setValue("view/theme", theme->currentIndex());
    bool rerender = options.compatibleWord != word->isChecked();
    const auto oldTypes = options.enabled;
    const auto oldQuick = options.quick;
    bool remove = options.useCache && memory->isChecked();
    options = {Destination(picker->currentIndex()),
               path->text(),
               !memory->isChecked(),
               word->isChecked(),
               trust->isChecked(),
               skip->isChecked(),
               skipOffice->isChecked()};
    options.enabled.clear();
    options.quick.clear();
    for (int i = 0; i < allowed.size(); ++i) {
        if (allowed[i]->isChecked())
            options.enabled << formats()[i].ext;
        if ((fast[i] && fast[i]->isChecked()) || formats()[i].quickOnly())
            options.quick << formats()[i].ext;
    }
    options.save();
    updateFormatNote();
    if (oldTypes != options.enabled && !updateTypes(options.enabled))
        QMessageBox::information(this, "Red",
                                 "Настройки сохранены. Список «Открыть с помощью» не удалось обновить.");

    const auto oldView = view;
    view = {zoomType->currentIndex() ? 1 - zoomType->currentIndex() : percent->value(),
            Layout(modes->checkedId()), key->keySequence(), ocr->isChecked()};
    updateOcr();
    view.save();
    updateKey();
    if (central->currentWidget() == book) {
        if (view.layout != oldView.layout) {
            previousMode = layoutMode == Layout::Compact ? Layout::Compact : Layout::Standard;
            applyLayout(view.layout);
        }
        if (view.zoom != oldView.zoom) {
            if (result.preview)
                quickView->setZoom(view.zoom);
            else
                reader->setZoom(view.zoom);
        }
    }
    if (remove)
        clearCache();
    auto type = formatOf(input);
    if (type && options.enabled.contains(type->ext) && preferences->isEnabled() &&
        ((!oldTypes.contains(type->ext) && !result.error.isEmpty()) ||
         (central->currentWidget() == book &&
          (oldQuick.contains(type->ext) != options.quick.contains(type->ext) ||
           (rerender && (type->ext == "doc" || type->ext == "docx") && !result.preview)))))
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

bool Window::confirmOpen(bool fast, QWidget *parent) {
    if (!isVisible())
        show();
    QMessageBox prompt(QMessageBox::Question, "Открыть документ?",
                       fast ? "Red прочитает документ старого формата на этом компьютере. "
                              "Открывайте только файлы из доверенных источников."
                            : "Для печатного вида Red использует LibreOffice, установленный на этом "
                              "компьютере. Обработка выполняется локально.\n\n"
                              "Открывайте только файлы из доверенных источников.",
                       QMessageBox::Open | QMessageBox::Cancel, parent ? parent : this);
    prompt.setDefaultButton(QMessageBox::Cancel);
    if (!fast) {
        auto skip = new QCheckBox("Больше не спрашивать");
        skip->setToolTip("Вернуть запрос можно в настройках на вкладке «Совместимость»");
        prompt.setCheckBox(skip);
    }
    if (prompt.exec() != QMessageBox::Open)
        return false;
    if (prompt.checkBox() && prompt.checkBox()->isChecked()) {
        options.skipOfficeWarning = true;
        QSettings().setValue("skipOfficeWarning", true);
    }
    return true;
}

void Window::open(QString name, bool startup, bool refresh, Action action) {
    auto requested = options;
    const auto type = formatOf(name);
    if (type) {
        // A system PDF handler can be Red itself. Never automatically hand a PDF back to it.
        if (type->direct() || type->quickOnly() || action != Action::Auto)
            requested.destination = Destination::Internal;
        if (action == Action::Quick && !requested.quick.contains(type->ext))
            requested.quick << type->ext;
        else if (action != Action::Auto && action != Action::Quick)
            requested.quick.removeAll(type->ext);
        const bool fast = requested.fast(*type);
        if (requested.enabled.contains(type->ext) && requested.needsWarning(*type, fast) &&
            !confirmOpen(fast))
            return;
        if (legacy(name))
            requested.legacyTrusted = true;
    }
    lastQuick = type && requested.fast(*type);
    retry->hide();
    quickView->bind({}, 100);
    quickView->hide();
    input = QFileInfo(name).absoluteFilePath();
    int id = ++serial;
    startupExternal = startup && requested.destination != Destination::Internal;
    preferences->setEnabled(false);
    printButton->setEnabled(false);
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
    hint->setText(type && type->direct() ? "Чтение страниц"
                  : lastQuick            ? "Быстрый просмотр"
                                         : "Подготовка печатного вида");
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
    connect(job, &QFutureWatcher<Loaded>::finished, this, [this, job, id, requested, action, type] {
        job->deleteLater();
        if (id != serial)
            return;
        preferences->setEnabled(true);
        printButton->setEnabled(true);
        auto loaded = job->result();
        result = loaded.result;
        if (!result.error.isEmpty()) {
            startupExternal = false;
            result.pdf.clear();
            showError(result.error);
            if (type && requested.enabled.contains(type->ext) && !type->direct() && !type->quickOnly()) {
                retry->setText(lastQuick ? "Открыть печатный вид" : "Открыть быстрый вид");
                retry->show();
            }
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
        if (!loaded.pdf && !result.preview) {
            // Only pay for the built-in reader if the external program failed to launch.
            try {
                loaded.pdf = Pdf::load(result.pdf);
            } catch (const QString &error) {
                showError(error);
                return;
            }
        }
        showPdf(loaded.pdf);
        if (action == Action::Save)
            saveAs();
        if (action == Action::Send)
            send();
    });
    // This single worker owns Rust handles and performs PDF validation.
    // The paint thread only receives immutable geometry and finished images.
    auto source = input;
    job->setFuture(QtConcurrent::run(&conversionThread, [source, requested, refresh, type] {
        Loaded value;
        value.result = convert(source, requested, refresh);
        if (requested.destination == Destination::Internal && !value.result.preview &&
            value.result.error.isEmpty()) {
            try {
                QElapsedTimer timer;
                timer.start();
                if (type && type->route == Route::Djvu)
                    value.pdf = Pdf::loadDjvu(value.result.directFile);
                else
                    value.pdf = Pdf::load(value.result.pdf, value.result.directFile);
                if (type && type->direct())
                    value.result.milliseconds = timer.elapsed();
            } catch (const QString &error) {
                value.result.error = error;
            }
        }
        return value;
    }));
}

void Window::showPdf(PdfPtr data) {
    const auto type = formatOf(input);
    if (!type || (!data && !result.preview)) {
        showError("Нет документа для просмотра.");
        return;
    }
    const bool fast = bool(result.preview);
    const bool djvu = type->route == Route::Djvu;
    subtitle->setText(type->direct()
                          ? type->label + "   ·   Только чтение"
                          : type->label + "   ·   " + type->ext.toUpper() + "   ·   Только чтение");
    save->setEnabled(!djvu && !type->quickOnly());
    external->setEnabled(!djvu && !type->quickOnly());
    pageTools->setVisible(!fast);
    width->setVisible(!fast);
    whole->setVisible(!fast);
    updateOcr();
    reader->setVisible(!fast);
    quickView->setVisible(fast);
    central->setCurrentWidget(book);
    previousMode = view.layout == Layout::Compact ? Layout::Compact : Layout::Standard;
    applyLayout(view.layout);
    show();
    if (fast) {
        quickView->bind(result.preview, view.zoom);
    } else {
        reader->setZoom(view.zoom);
        int count = data->sizes.size();
        number->setRange(1, count);
        pages->setText("из " + QString::number(count));
        reader->showPdf(std::move(data));
    }
    QString route = type->direct()  ? QString("Прямое открытие")
                    : fast          ? QString("Быстрый просмотр")
                    : result.office ? QString("LibreOffice")
                                    : QString("Печатный вид");
    QString detail =
        type->direct()  ? type->ext.toUpper()
        : fast          ? (result.preview->sheets.isEmpty() ? "Текст без оформления" : "Данные без пересчёта")
        : result.cached ? (options.useCache ? "Из кеша" : "Из памяти")
                        : "PDF готов";
    status->setText(QString("%1    ·    %2    ·    %3 мс").arg(route, detail).arg(result.milliseconds));
    focusView();
    if (layoutMode == Layout::Reading)
        message("Режим чтения    ·    Выход — " + view.key.toString(QKeySequence::NativeText) + " или Esc");
    emit ready();
}
} // namespace Red
