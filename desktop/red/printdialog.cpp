#include "printing.h"
#include "theme.h"
#include "window.h"
#include <QtConcurrent>

namespace Red {
namespace {
QLabel *caption(const QString &text, const QString &name = {}) {
    auto label = new QLabel(text);
    label->setTextFormat(Qt::PlainText);
    label->setObjectName(name);
    return label;
}
struct PreviewImage {
    QImage image;
    QString error;
};
struct Destinations {
    QStringList names;
    QString preferred;
};
class PrintDialog final : public QDialog {
    QThreadPool *pool;
    Options options;
    std::function<bool()> confirm;
    QVector<PrintFile> files;
    QTableWidget *list = new QTableWidget(0, 2);
    QComboBox *printer = new QComboBox, *paper = new QComboBox, *orientation = new QComboBox,
              *color = new QComboBox, *sides = new QComboBox, *scale = new QComboBox;
    QSpinBox *copies = new QSpinBox;
    QLineEdit *range = new QLineEdit;
    QPushButton *only = new QPushButton("Текущая"), *all = new QPushButton("Все");
    QToolButton *up, *down, *remove, *back, *forward;
    QPushButton *go = new QPushButton, *cancel = new QPushButton("Отмена");
    QLabel *summary = caption(""), *pageLabel = caption(""), *issue = caption("", "printError"),
           *image = caption("Добавьте документ для просмотра"), *sourceName = caption("", "section");
    QWidget *controls = new QWidget;
    QImage bitmap;
    int page = 0, revision = 0, total = 0;
    bool finding = true, preparing = false;
    ProgressPtr busy;
    QTimer progressTimer, previewTimer;

    int row() const { return list->currentRow(); }
    PrintOptions choices() const {
        PrintOptions value;
        value.printer = printer->currentData().toString();
        value.paper = paper->currentText();
        value.orientation = orientation->currentIndex();
        value.originalSize = scale->currentIndex() == 1;
        value.mono = color->currentIndex() == 1;
        value.sides = value.printer.isEmpty() ? 0 : sides->currentIndex();
        value.copies = value.printer.isEmpty() ? 1 : copies->value();
        return value;
    }
    void updateSummary() {
        total = 0;
        QString error;
        for (int i = 0; i < files.size(); ++i) {
            const auto &file = files[i];
            auto pages = printPages(file.range, file.count);
            QString value = file.range.trimmed().isEmpty() ? QString("Все (%1)").arg(file.count) : file.range;
            if (pages.isEmpty()) {
                value = "Ошибка";
                if (error.isEmpty())
                    error = QFileInfo(file.path).fileName() + " — " +
                            (file.error.isEmpty() ? QString("укажите страницы от 1 до %1").arg(file.count)
                                                  : file.error);
            }
            list->item(i, 1)->setText(value);
            list->item(i, 1)->setToolTip(file.error.isEmpty() ? value : file.error);
            total += pages.size();
        }
        issue->setText(error);
        issue->setVisible(!error.isEmpty());
        if (!busy)
            summary->setText(QString("Документов: %1    ·    Страниц: %2").arg(files.size()).arg(total));
        const bool toFile = printer->currentData().toString().isEmpty();
        sides->setEnabled(!toFile);
        copies->setEnabled(!toFile);
        go->setText(toFile ? "Сохранить PDF…" : "Печать");
        go->setEnabled(!finding && !busy && error.isEmpty() && total > 0);
    }
    void updateImage() {
        if (bitmap.isNull())
            return;
        const QSize target = image->size() - QSize(16, 16);
        if (target.width() > 0 && target.height() > 0)
            image->setPixmap(
                QPixmap::fromImage(bitmap.scaled(target, Qt::KeepAspectRatio, Qt::SmoothTransformation)));
    }
    bool eventFilter(QObject *obj, QEvent *event) override {
        if (obj == image && event->type() == QEvent::Resize)
            updateImage();
        return QDialog::eventFilter(obj, event);
    }
    void refresh() {
        ++revision;
        bitmap = {};
        previewTimer.stop();
        int i = row();
        int count = i >= 0 ? files[i].count : 0;
        back->setEnabled(page > 0);
        forward->setEnabled(page + 1 < count);
        only->setEnabled(count > 0);
        all->setEnabled(count > 0);
        range->setEnabled(count > 0);
        up->setEnabled(i > 0);
        down->setEnabled(i >= 0 && i + 1 < files.size());
        remove->setEnabled(i >= 0);
        pageLabel->setText(count ? QString("%1 из %2").arg(page + 1).arg(count) : "—");
        sourceName->setText(i < 0 ? "Предпросмотр"
                                  : sourceName->fontMetrics().elidedText(QFileInfo(files[i].path).fileName(),
                                                                         Qt::ElideMiddle, 325));
        image->setText(i < 0   ? "Добавьте документы в очередь"
                       : count ? "Подготовка страницы…"
                               : "Нет предпросмотра");
        if (count)
            previewTimer.start(70);
    }
    void preview() {
        const int request = revision;
        auto job = new QFutureWatcher<PreviewImage>(this);
        connect(job, &QFutureWatcher<PreviewImage>::finished, this, [this, request, job] {
            job->deleteLater();
            if (request != revision)
                return;
            auto value = job->result();
            bitmap = value.image;
            if (bitmap.isNull())
                image->setText(value.error);
            else
                updateImage();
        });
        job->setFuture(QtConcurrent::run(pool, [file = files[row()], index = page, cfg = choices()] {
            PreviewImage value;
            value.image = printPreview(file, index, cfg, value.error);
            return value;
        }));
    }
    void selectRow(int firstPage = 0) {
        const int i = row();
        range->setText(i >= 0 ? files[i].range : QString());
        page = i >= 0 ? qBound(0, firstPage, qMax(0, files[i].count - 1)) : 0;
        refresh();
        updateSummary();
    }
    void populate(int selected, int firstPage = 0) {
        QSignalBlocker guard(list);
        list->setRowCount(0);
        for (const auto &file : qAsConst(files)) {
            int i = list->rowCount();
            list->insertRow(i);
            auto item = new QTableWidgetItem(QFileInfo(file.path).fileName());
            item->setToolTip(file.path);
            list->setItem(i, 0, item);
            list->setItem(i, 1, new QTableWidgetItem);
        }
        if (!files.isEmpty())
            list->setCurrentCell(qBound(0, selected, files.size() - 1), 0);
        selectRow(firstPage);
    }
    void moveRow(int offset) {
        int i = row();
        files.move(i, i + offset);
        populate(i + offset, page);
    }
    void setBusy(ProgressPtr progress, bool adding = false) {
        busy = progress;
        preparing = adding;
        controls->setEnabled(!busy);
        cancel->setText(busy ? "Остановить" : "Отмена");
        if (busy) {
            progressTimer.start(150);
            summary->setText(adding ? "Подготовка документов…" : "Подготовка задания…");
        } else {
            progressTimer.stop();
            cancel->setEnabled(true);
        }
        updateSummary();
    }
    void add(QStringList names, QByteArray existing = {}, int initial = 0) {
        if (names.isEmpty() || busy)
            return;
        Options prefs = options;
        for (const auto &path : qAsConst(names)) {
            const auto type = formatOf(path);
            if (existing.isEmpty() && type && prefs.enabled.contains(type->ext) &&
                prefs.needsWarning(*type, false)) {
                if (!confirm())
                    return;
                break;
            }
        }
        prefs.legacyTrusted = true; // consent verified for the selected print batch above
        auto progress = std::make_shared<PrintProgress>();
        setBusy(progress, true);
        auto job = new QFutureWatcher<QVector<PrintFile>>(this);
        connect(job, &QFutureWatcher<QVector<PrintFile>>::finished, this, [this, job, initial] {
            job->deleteLater();
            const bool stopped = busy->phase == PrintProgress::Cancelled;
            setBusy({});
            if (!stopped) {
                int i = files.size();
                files += job->result();
                populate(i, initial);
            }
        });
        job->setFuture(QtConcurrent::run(pool, [names, prefs, existing, progress] {
            QVector<PrintFile> added;
            for (const auto &name : names) {
                if (progress->phase != PrintProgress::Working)
                    break;
                added << preparePrint(name, prefs, names.size() == 1 ? existing : QByteArray());
                ++progress->done;
            }
            return added;
        }));
    }
    void start() {
        if (!go->isEnabled())
            return;
        auto settings = choices();
        if (settings.printer.isEmpty()) {
            auto path = QFileDialog::getSaveFileName(this, "Сохранить задание в PDF",
                                                     QDir::home().filePath("Печать.pdf"), "PDF (*.pdf)");
            if (path.isEmpty())
                return;
            if (!path.endsWith(".pdf", Qt::CaseInsensitive)) {
                path += ".pdf";
                if (QFileInfo::exists(path) &&
                    QMessageBox::question(this, "Заменить файл?", path, QMessageBox::Yes | QMessageBox::No,
                                          QMessageBox::No) != QMessageBox::Yes)
                    return;
            }
            settings.output = path;
        }
        auto progress = std::make_shared<PrintProgress>();
        setBusy(progress);
        auto job = new QFutureWatcher<PrintResult>(this);
        connect(job, &QFutureWatcher<PrintResult>::finished, this, [this, job] {
            job->deleteLater();
            const auto result = job->result();
            setBusy({});
            if (!result.error.isEmpty()) {
                issue->setText(result.error);
                issue->show();
                return;
            }
            message = result.job ? QString("Задание №%1 передано в CUPS").arg(result.job)
                                 : QString("Сохранено в PDF · страниц: %1").arg(result.pages);
            accept();
        });
        job->setFuture(QtConcurrent::run(
            pool, [queue = files, settings, progress] { return printQueue(queue, settings, progress); }));
    }
    void reject() override {
        if (busy) {
            busy->stop();
            cancel->setEnabled(false);
            return;
        }
        QDialog::reject();
    }
    void setRange(QString value) {
        if (row() < 0)
            return;
        files[row()].range = value;
        range->setText(value);
        updateSummary();
    }
    void browse() {
        auto paths = QFileDialog::getOpenFileNames(this, "Добавить документы в очередь", {},
                                                   filters(options.enabled).join(";;"));
        add(paths);
    }
    void dragEnterEvent(QDragEnterEvent *event) override {
        if (!busy && event->mimeData()->hasUrls())
            event->acceptProposedAction();
    }
    void dropEvent(QDropEvent *event) override {
        if (busy)
            return;
        QStringList paths;
        for (const auto &url : event->mimeData()->urls()) {
            if (!url.isLocalFile())
                return;
            paths << url.toLocalFile();
        }
        event->acceptProposedAction();
        add(paths);
    }

public:
    QString message;
    PrintDialog(Window *parent, QThreadPool *thread, const Options &prefs, std::function<bool()> check)
        : QDialog(parent), pool(thread), options(prefs), confirm(std::move(check)) {
        setWindowTitle("Печать — Red");
        setObjectName("printDialog");
        setAcceptDrops(true);
        const auto available = parent->screen()->availableGeometry().size();
        resize(qMin(990, available.width() - 30), qMin(690, available.height() - 55));
        auto body = new QVBoxLayout(this);
        body->setContentsMargins(18, 16, 18, 14);
        body->setSpacing(12);
        body->addWidget(controls, 1);
        auto panels = new QHBoxLayout(controls);
        panels->setContentsMargins(0, 0, 0, 0);
        panels->setSpacing(16);
        auto card = new QFrame;
        card->setObjectName("printCard");
        auto layout = new QVBoxLayout(card);
        layout->setContentsMargins(14, 12, 14, 12);
        layout->setSpacing(9);
        auto scroll = new QScrollArea;
        scroll->setFrameShape(QFrame::NoFrame);
        scroll->setWidgetResizable(true);
        scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        scroll->setWidget(card);
        scroll->setMinimumWidth(424);
        panels->addWidget(scroll, 9);
        auto action = [this](QHBoxLayout *row, QString glyph, QString tip, std::function<void()> fn) {
            auto button = new QToolButton;
            button->setIcon(icon(glyph));
            button->setToolTip(tip);
            button->setAccessibleName(tip);
            connect(button, &QToolButton::clicked, this, fn);
            row->addWidget(button);
            return button;
        };
        auto top = new QHBoxLayout;
        top->addWidget(caption("Документы", "section"), 1);
        auto append = new QPushButton(icon("plus"), " Добавить файлы");
        append->setObjectName("addFiles");
        connect(append, &QPushButton::clicked, this, &PrintDialog::browse);
        top->addWidget(append);
        up = action(top, "chevron-up", "Выше", [this] { moveRow(-1); });
        down = action(top, "chevron-down", "Ниже", [this] { moveRow(1); });
        remove = action(top, "trash-2", "Удалить из очереди", [this] {
            int i = row();
            files.removeAt(i);
            populate(i);
        });
        layout->addLayout(top);
        list->setObjectName("printList");
        list->setHorizontalHeaderLabels({"Файл", "Страницы"});
        list->horizontalHeader()->setSectionResizeMode(0, QHeaderView::Stretch);
        list->setColumnWidth(1, 105);
        list->setMinimumHeight(98);
        list->setAlternatingRowColors(true);
        list->setSelectionBehavior(QAbstractItemView::SelectRows);
        list->setSelectionMode(QAbstractItemView::SingleSelection);
        list->setEditTriggers(QAbstractItemView::NoEditTriggers);
        list->setShowGrid(false);
        list->setTextElideMode(Qt::ElideMiddle);
        list->verticalHeader()->setDefaultSectionSize(32);
        list->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        layout->addWidget(list, 1);
        connect(list, &QTableWidget::currentCellChanged, this, [this] { selectRow(); });
        auto pages = new QHBoxLayout;
        pages->addWidget(caption("Страницы"));
        range->setPlaceholderText("Все или 1–3, 5");
        range->setObjectName("printRange");
        range->setAccessibleName("Страницы выбранного документа");
        range->setMaxLength(1024);
        range->setClearButtonEnabled(true);
        pages->addWidget(range, 1);
        pages->addWidget(only);
        pages->addWidget(all);
        layout->addLayout(pages);
        connect(only, &QPushButton::clicked, this, [this] { setRange(QString::number(page + 1)); });
        connect(all, &QPushButton::clicked, this, [this] { setRange({}); });
        connect(range, &QLineEdit::textEdited, this, [this](QString value) {
            if (row() >= 0) {
                files[row()].range = value;
                updateSummary();
            }
        });
        layout->addWidget(caption("Параметры печати", "section"));
        auto settings = new QGridLayout;
        settings->setHorizontalSpacing(10);
        settings->setVerticalSpacing(7);
        auto field = [&](int row, int column, QString name, QWidget *input) {
            auto title = caption(name, "sub");
            title->setBuddy(input);
            input->setAccessibleName(name);
            settings->addWidget(title, row * 2, column);
            settings->addWidget(input, row * 2 + 1, column);
        };
        printer->setObjectName("printer");
        printer->setEnabled(false);
        printer->addItem("Сохранить в PDF", QString());
        field(0, 0, "Принтер", printer);
        copies->setRange(1, 999);
        copies->setObjectName("copies");
        field(0, 1, "Копии", copies);
        paper->addItems({"A4", "A3", "A5", "Letter", "Legal"});
        field(1, 0, "Бумага", paper);
        orientation->addItems({"Автоматически", "Книжная", "Альбомная"});
        field(1, 1, "Ориентация", orientation);
        color->addItems({"Цветная", "Оттенки серого"});
        field(2, 0, "Цвет", color);
        sides->addItems({"Односторонняя", "По длинному краю", "По короткому краю"});
        sides->setToolTip("При двусторонней печати каждый документ начинается с нового листа.");
        field(2, 1, "Стороны", sides);
        scale->addItems({"Вписать в лист · поля 5 мм", "100 % · возможна обрезка"});
        scale->setAccessibleName("Масштаб");
        settings->addWidget(caption("Масштаб", "sub"), 6, 0, 1, 2);
        settings->addWidget(scale, 7, 0, 1, 2);
        for (auto combo : {printer, paper, orientation, sides, color, scale}) {
            combo->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
            combo->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
            combo->setFocusPolicy(Qt::StrongFocus);
        }
        settings->setColumnStretch(0, 1);
        settings->setColumnStretch(1, 1);
        layout->addLayout(settings);
        auto previewFrame = new QFrame;
        previewFrame->setObjectName("printPreview");
        auto right = new QVBoxLayout(previewFrame);
        right->setContentsMargins(12, 14, 12, 10);
        sourceName->setAlignment(Qt::AlignCenter);
        sourceName->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
        right->addWidget(sourceName);
        image->setAlignment(Qt::AlignCenter);
        image->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Ignored);
        image->setObjectName("previewPage");
        image->installEventFilter(this);
        right->addWidget(image, 1);
        auto nav = new QHBoxLayout;
        nav->addStretch();
        back = action(nav, "chevron-up", "Предыдущая страница", [this] {
            --page;
            refresh();
        });
        nav->addWidget(pageLabel);
        forward = action(nav, "chevron-down", "Следующая страница", [this] {
            ++page;
            refresh();
        });
        nav->addStretch();
        right->addLayout(nav);
        panels->addWidget(previewFrame, 11);
        issue->setWordWrap(true);
        body->addWidget(issue);
        auto buttons = new QHBoxLayout;
        buttons->addWidget(summary, 1);
        buttons->addWidget(cancel);
        go->setObjectName("primary");
        go->setMinimumWidth(140);
        buttons->addWidget(go);
        for (auto button : findChildren<QPushButton *>())
            button->setAutoDefault(false);
        body->addLayout(buttons);
        connect(cancel, &QPushButton::clicked, this, &PrintDialog::reject);
        connect(go, &QPushButton::clicked, this, &PrintDialog::start);
        for (auto combo : {paper, orientation, color, scale})
            connect(combo, QOverload<int>::of(&QComboBox::currentIndexChanged), this, &PrintDialog::refresh);
        connect(printer, QOverload<int>::of(&QComboBox::currentIndexChanged), this,
                &PrintDialog::updateSummary);
        previewTimer.setSingleShot(true);
        connect(&previewTimer, &QTimer::timeout, this, &PrintDialog::preview);
        connect(&progressTimer, &QTimer::timeout, this, [this] {
            if (!busy)
                return;
            if (busy->phase == PrintProgress::Cancelled)
                summary->setText("Остановка после текущей операции…");
            else if (busy->phase == PrintProgress::Sending)
                summary->setText("Передача задания…");
            else if (preparing)
                summary->setText(QString("Подготовлено документов: %1").arg(busy->done.load()));
            else
                summary->setText(QString("Подготовлено страниц: %1 из %2").arg(busy->done.load()).arg(total));
        });
        selectRow();
        auto job = new QFutureWatcher<Destinations>(this);
        connect(job, &QFutureWatcher<Destinations>::finished, this, [this, job] {
            auto found = job->result();
            job->deleteLater();
            for (const auto &name : found.names)
                printer->addItem(name, name);
            if (!found.preferred.isEmpty())
                printer->setCurrentIndex(qMax(0, printer->findData(found.preferred)));
            printer->setEnabled(true);
            finding = false;
            updateSummary();
        });
        job->setFuture(QtConcurrent::run([] {
            Destinations result;
            result.names = printers(result.preferred);
            return result;
        }));
    }
    void initialFiles(QStringList names, QByteArray bytes, int firstPage, bool choose) {
        if (choose)
            browse();
        else
            add(names, bytes, firstPage);
    }
    void rememberConsent() { options.skipOfficeWarning = true; }
};
} // namespace

void Window::printFiles(QStringList names, bool choose) {
    if (!preferences->isEnabled())
        return;
    QByteArray bytes;
    int first = 0;
    if (names.isEmpty() && !choose && central->currentWidget() == book) {
        names << input;
        bytes = result.pdf;
        if (!result.preview)
            first = reader->currentPage();
    }
    PrintDialog dlg(this, &conversionThread, options, [&] {
        if (!confirmOpen(false, &dlg))
            return false;
        if (options.skipOfficeWarning)
            dlg.rememberConsent();
        return true;
    });
    QTimer::singleShot(0, &dlg, [&] { dlg.initialFiles(names, bytes, first, choose); });
    if (dlg.exec() == QDialog::Accepted)
        message(dlg.message);
}
} // namespace Red
