#include "office.h"
#include "printing.h"

namespace OfficePrint {
QString normalizePages(QString text, int total) {
    // CUPS page-ranges are positive, ordered and disjoint. Never turn invalid
    // input into the empty parameter, which would print the entire file.
    if (total < 1 || text.trimmed().isEmpty() || text.size() > 1024)
        throw QString("Укажите номера страниц.");
    text.replace(QChar(0x2013), '-');
    const QRegularExpression interval(R"(^\s*([0-9]+)\s*(?:-\s*([0-9]+))?\s*$)");
    QList<QPair<int, int>> ranges;
    for (const auto &part : text.split(',')) {
        auto matched = interval.match(part);
        int start = matched.captured(1).toInt();
        int end = matched.captured(2).isEmpty() ? start : matched.captured(2).toInt();
        if (!matched.hasMatch() || start < 1 || end < start || end > total)
            throw QString("Проверьте диапазон. Доступны страницы от 1 до %1.").arg(total);
        ranges.append(qMakePair(start, end));
    }
    std::sort(ranges.begin(), ranges.end());
    QStringList result;
    auto add = [&](int a, int b) {
        result << (a == b ? QString::number(a) : QString("%1-%2").arg(a).arg(b));
    };
    auto current = ranges.takeFirst();
    for (auto next : ranges) {
        if (next.first - current.second > 1) {
            add(current.first, current.second);
            current = next;
        } else {
            current.second = qMax(current.second, next.second);
        }
    }
    add(current.first, current.second);
    return result.join(',');
}

QStringList printers(const QByteArray &output, QString &preferred) {
    QStringList names;
    preferred.clear();
    for (const auto &line : QString::fromUtf8(output).split('\n')) {
        if (line.startsWith("printer ")) {
            const QString name = line.simplified().section(' ', 1, 1);
            if (!name.isEmpty() && !names.contains(name))
                names << name;
        } else if (line.startsWith("system default destination: ")) {
            preferred = line.section(": ", 1).trimmed();
        }
    }
    return names;
}

QStringList arguments(const Job &job, const QString &title, const QString &file) {
    if (job.printer.isEmpty() || job.copies < 1 || job.copies > 999)
        throw QString("Выберите принтер и число копий.");
    QStringList args{"-d", job.printer, "-n", QString::number(job.copies), "-t", title};
    if (!job.pages.isEmpty())
        args << "-P" << job.pages;
    if (!job.sides.isEmpty())
        args << "-o" << ("sides=" + job.sides);
    if (job.monochrome)
        args << "-o" << "print-color-mode=monochrome";
    return args << "--" << file;
}

QString submit(const QString &command, const Job &job, const QString &title, const QByteArray &pdf) {
    if (!pdf.startsWith("%PDF-"))
        throw QString("Не удалось сформировать PDF для печати.");
    QTemporaryDir tmp;
    if (!tmp.isValid())
        throw QString("Не удалось создать временную папку.");
    auto file = tmp.filePath("document.pdf");
    writeBytes(file, pdf);
    QProcess lp;
    lp.start(command, arguments(job, title, file));
    if (!lp.waitForStarted(4000))
        throw QString("Не удалось запустить клиент CUPS.");
    if (!lp.waitForFinished(30000)) {
        lp.kill();
        lp.waitForFinished(2000);
        throw QString("Нет ответа CUPS. Проверьте очередь перед повторной печатью.");
    }
    if (lp.exitStatus() != QProcess::NormalExit || lp.exitCode() != 0)
        throw QString("Ошибка печати. ") + QString::fromLocal8Bit(lp.readAllStandardError()).trimmed().left(512);
    return QString::fromLocal8Bit(lp.readAllStandardOutput()).trimmed().left(200);
}

// Run discovery only after the user chooses Print. No shell is involved.
static Job choose(QWidget *parent, const QString &lpstat, int page, int total) {
    QDialog dialog(parent);
    dialog.setWindowTitle("Печать");
    dialog.setObjectName("printOptions");
    auto form = new QFormLayout(&dialog);
    auto queue = new QComboBox;
    queue->setMinimumWidth(280);
    queue->setObjectName("printQueue");
    form->addRow("Принтер", queue);
    auto copies = new QSpinBox;
    copies->setRange(1, 999);
    form->addRow("Копий", copies);
    auto mode = new QComboBox;
    mode->addItems({"Все страницы", QString("Текущая страница (%1)").arg(page), "Указать страницы"});
    form->addRow("Печатать", mode);
    auto pages = new QLineEdit;
    pages->setObjectName("pageRanges");
    pages->setPlaceholderText("Например, 1, 3–5");
    pages->setMaxLength(1024);
    pages->hide();
    form->addRow("", pages);
    QObject::connect(mode, QOverload<int>::of(&QComboBox::currentIndexChanged), &dialog, [pages](int n) {
        pages->setVisible(n == 2);
        if (n == 2)
            pages->setFocus();
    });
    auto sides = new QComboBox;
    sides->addItem("Как в настройках принтера", QString());
    sides->addItem("Односторонняя", "one-sided");
    sides->addItem("Двусторонняя по длинному краю", "two-sided-long-edge");
    sides->addItem("Двусторонняя по короткому краю", "two-sided-short-edge");
    form->addRow("Стороны", sides);
    auto mono = new QCheckBox("Чёрно-белая печать");
    form->addRow("", mono);
    auto hint = new QLabel("Поиск принтеров…");
    hint->setWordWrap(true);
    form->addRow(hint);
    auto buttons = new QDialogButtonBox(QDialogButtonBox::Cancel);
    auto print = buttons->addButton("Печать", QDialogButtonBox::AcceptRole);
    print->setEnabled(false);
    form->addRow(buttons);
    Job result;
    QObject::connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    QObject::connect(buttons, &QDialogButtonBox::accepted, &dialog, [&] {
        if (queue->currentIndex() < 0)
            return;
        try {
            auto selection = mode->currentIndex();
            auto range = selection == 2 ? normalizePages(pages->text(), total) :
                         selection == 1 ? QString::number(page) : QString();
            result = {queue->currentText(), range, copies->value(), sides->currentData().toString(), mono->isChecked()};
            dialog.accept();
        } catch (const QString &error) {
            hint->setText(error);
            pages->setFocus();
        }
    });
    QProcess query;
    auto env = QProcessEnvironment::systemEnvironment();
    env.insert("LC_ALL", "C");
    query.setProcessEnvironment(env);
    QObject::connect(&query, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished),
                     &dialog, [&](int, QProcess::ExitStatus) {
        QString preferred;
        queue->addItems(printers(query.readAllStandardOutput(), preferred));
        if (queue->count()) {
            queue->setCurrentIndex(qMax(0, queue->findText(preferred)));
            print->setEnabled(true);
            hint->setText("Параметры цвета и сторон зависят от принтера.");
        } else {
            hint->setText("Нет доступных принтеров. Проверьте настройки CUPS или сохраните PDF.");
        }
    });
    QObject::connect(&query, &QProcess::errorOccurred, &dialog, [hint] {
        hint->setText("Не удалось получить список принтеров CUPS.");
    });
    query.start(lpstat, {"-p", "-d"});
    QTimer::singleShot(8000, &query, [&query] {
        if (query.state() != QProcess::NotRunning)
            query.kill();
    });
    dialog.exec();
    if (query.state() != QProcess::NotRunning) {
        query.kill();
        query.waitForFinished(1000);
    }
    return result;
}

class PageView : public QScrollArea {
    QLabel *sheet = new QLabel;
    QPixmap original;
    int fit = 0;
    void refresh() {
        if (original.isNull())
            return;
        QSize size = original.size();
        auto available = viewport()->size() - QSize(36, 36);
        if (available.width() < 1 || available.height() < 1)
            return;
        if (fit == 0)
            size.scale(available, Qt::KeepAspectRatio);
        else if (fit < 0)
            size.scale(available.width(), 100000, Qt::KeepAspectRatio);
        else
            size *= fit / 100.;
        // The label draws directly from the source pixmap at the new size.
        sheet->resize(size);
    }
    void resizeEvent(QResizeEvent *event) override {
        QScrollArea::resizeEvent(event);
        refresh();
    }
public:
    PageView() {
        setAlignment(Qt::AlignCenter);
        setObjectName("printCanvas");
        setFrameShape(QFrame::NoFrame);
        sheet->setScaledContents(true);
        setWidget(sheet);
    }
    void setFit(int value) { fit = value; refresh(); }
    void showImage(const QByteArray &png) {
        QPixmap image;
        if (!image.loadFromData(png, "PNG"))
            throw QString("Не удалось прочитать изображение страницы.");
        original = image;
        sheet->setPixmap(original);
        refresh();
        verticalScrollBar()->setValue(0);
        horizontalScrollBar()->setValue(0);
    }
};
}

void OfficeWindow::previewPages(int total, const std::function<QByteArray(int)> &render,
                                const std::function<QByteArray()> &pdf) {
    if (total < 1)
        throw QString("Нет страниц для печати.");
    QDialog dialog(this);
    dialog.setObjectName("printPreview");
    dialog.setWindowTitle("Предварительный просмотр и печать");
    dialog.resize(QSize(960, 820).boundedTo(screen()->availableGeometry().size() - QSize(24, 60)));
    auto layout = new QVBoxLayout(&dialog);
    auto line = row(nullptr, 6);
    layout->addLayout(line);
    auto prev = new QPushButton("Назад"), next = new QPushButton("Далее");
    auto number = new QSpinBox;
    number->setRange(1, total);
    number->setKeyboardTracking(false);
    number->setAccessibleName("Номер страницы");
    line->addWidget(prev);
    line->addWidget(number);
    line->addWidget(new QLabel(QString("из %1").arg(total)));
    line->addWidget(next);
    line->addStretch();
    auto zoomBox = new QComboBox;
    zoomBox->addItem("Вся страница", 0);
    zoomBox->addItem("По ширине", -1);
    for (auto z : {50, 75, 100, 125, 150, 200})
        zoomBox->addItem(QString::number(z) + " %", z);
    line->addWidget(zoomBox);
    auto page = new OfficePrint::PageView;
    layout->addWidget(page, 1);
    auto actions = row(nullptr, 8);
    layout->addLayout(actions);
    auto save = new QPushButton(glyph("file-down", accent), "Сохранить PDF…");
    auto print = new QPushButton(glyph("printer", accent), "Печать…");
    auto done = new QPushButton("Закрыть");
    actions->addWidget(save);
    actions->addStretch();
    actions->addWidget(print);
    actions->addWidget(done);
    for (auto button : {prev, next, save, print, done})
        button->setAutoDefault(false);
    connect(zoomBox, QOverload<int>::of(&QComboBox::currentIndexChanged), &dialog,
            [page, zoomBox] { page->setFit(zoomBox->currentData().toInt()); });
    int current = 1;
    auto display = [&](int n) {
        page->showImage(render(n-1));
        prev->setEnabled(n > 1);
        next->setEnabled(n < total);
        current = n;
    };
    connect(number, QOverload<int>::of(&QSpinBox::valueChanged), &dialog, [&](int n) {
        if (!attempt([&] { display(n); })) {
            QSignalBlocker guard(number);
            number->setValue(current);
        }
    });
    connect(prev, &QPushButton::clicked, number, &QSpinBox::stepDown);
    connect(next, &QPushButton::clicked, number, &QSpinBox::stepUp);
    connect(new QShortcut(Qt::Key_PageDown, &dialog), &QShortcut::activated, next, &QPushButton::click);
    connect(new QShortcut(Qt::Key_PageUp, &dialog), &QShortcut::activated, prev, &QPushButton::click);
    connect(done, &QPushButton::clicked, &dialog, &QDialog::accept);
    connect(save, &QPushButton::clicked, &dialog, [&] {
        attempt([&] {
            auto name = destination("pdf");
            if (!name.isEmpty()) {
                writeBytes(name, pdf());
                message("PDF сохранён");
            }
        });
    });
    connect(print, &QPushButton::clicked, &dialog, [&] {
        attempt([&] {
            const auto lp = QStandardPaths::findExecutable("lp");
            const auto lpstat = QStandardPaths::findExecutable("lpstat");
            if (lp.isEmpty() || lpstat.isEmpty())
                throw QString("Установите клиент CUPS с командами lp и lpstat или сохраните PDF.");
            const auto job = OfficePrint::choose(&dialog, lpstat, current, total);
            if (job.printer.isEmpty())
                return;
            auto data = pdf();
            auto title = path.isEmpty() ? qApp->applicationName() : QFileInfo(path).fileName();
            QString result;
            worker.run([&](Engine &) { result = OfficePrint::submit(lp, job, title, data); });
            dialog.accept();
            message(result.isEmpty() ? QString("Задание передано в очередь печати") : result);
        });
    });
    display(1);
    dialog.exec();
}
