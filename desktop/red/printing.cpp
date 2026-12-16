#include <poppler.h>
#include <cairo-pdf.h>
#include <cups/cups.h>
#include "printing.h"
#include "reader.h"
#include <QPdfWriter>

namespace Red {
QStringList printers(QString &defaultPrinter) {
    cups_dest_t *list = nullptr;
    int count = cupsGetDests(&list);
    QStringList names;
    for (int i = 0; i < count; ++i) {
        const auto name = QString::fromUtf8(list[i].name);
        if (!names.contains(name))
            names << name;
        if (list[i].is_default)
            defaultPrinter = name;
    }
    cupsFreeDests(count, list);
    return names;
}

QVector<int> printPages(const QString &spec, int count) {
    if (count < 1 || count > 10000)
        return {};
    QString range = spec.trimmed();
    if (range.isEmpty())
        range = "1-" + QString::number(count);
    range.replace(QChar(0x2013), '-');
    const QRegularExpression interval("^\\s*(\\d+)\\s*(?:-\\s*(\\d+))?\\s*$");
    QVector<int> pages;
    QBitArray seen(count);
    for (const auto &part : range.split(',')) {
        const auto match = interval.match(part);
        if (!match.hasMatch())
            return {};
        int first = match.captured(1).toInt();
        int last = match.captured(2).isEmpty() ? first : match.captured(2).toInt();
        if (first < 1 || last < first || last > count)
            return {};
        for (int n = first - 1; n < last; ++n)
            if (!seen.testBit(n)) {
                seen.setBit(n);
                pages.append(n);
            }
    }
    return pages;
}

namespace {
void require(bool ok, const QString &error) {
    if (!ok)
        throw error;
}

using Surface = std::unique_ptr<cairo_surface_t, decltype(&cairo_surface_destroy)>;
using Context = std::unique_ptr<cairo_t, decltype(&cairo_destroy)>;
using Page = std::unique_ptr<PopplerPage, decltype(&g_object_unref)>;
using Document = std::unique_ptr<PopplerDocument, decltype(&g_object_unref)>;

Surface surfaceFor(QImage &image) {
    require(!image.isNull(), "Недостаточно памяти для страницы.");
    return Surface(cairo_image_surface_create_for_data(image.bits(), CAIRO_FORMAT_RGB24, image.width(),
                                                       image.height(), image.bytesPerLine()),
                   cairo_surface_destroy);
}

// The three grid-only Excel types are read as saved values, never launched with macros.
void printGrid(const Preview &preview, const QString &target) {
    QFile out(target);
    require(out.open(QIODevice::WriteOnly), "Не удалось создать временный файл.");
    QPdfWriter writer(&out);
    writer.setPageSize(QPageSize(QPageSize::A4));
    writer.setPageOrientation(QPageLayout::Landscape);
    writer.setResolution(96);
    QPainter painter(&writer);
    require(painter.isActive(), "Не удалось подготовить сетку для печати.");
    int page = 0;
    for (const auto &sheet : preview.sheets) {
        if (sheet.values.isEmpty())
            continue;
        require(qint64(sheet.rows) * sheet.columns <= 1000000, "Слишком большая сетка для печати.");
        for (int col = 0; col < sheet.columns;) {
            int end = col, used = 0;
            while (end < sheet.columns && used + sheet.widths.value(end, 118) <= writer.width())
                used += sheet.widths.value(end++, 118);
            require(end > col, "Столбец шире страницы.");
            const int flags = Qt::AlignVCenter | Qt::TextWordWrap | Qt::TextWrapAnywhere;
            const QFont cellFont("Liberation Sans", 10);
            const QFontMetrics metrics(cellFont, &writer);
            int y = writer.height();
            for (int row = 0; row < sheet.rows; ++row) {
                int height = 28;
                for (int c = col; c < end; ++c) {
                    const QRect box(0, 0, sheet.widths.value(c, 118) - 8, writer.height());
                    height = qMax(height, metrics.boundingRect(box, flags, sheet.at(row, c)).height() + 8);
                }
                require(height <= writer.height() - 45, "Строка таблицы не помещается на странице.");
                if (y + height > writer.height()) {
                    require(page < 10000 && (page++ == 0 || writer.newPage()),
                            "Не удалось добавить страницу.");
                    painter.setPen(Qt::black);
                    painter.setFont(QFont("Liberation Sans", 12, QFont::Bold));
                    painter.drawText(0, 25, sheet.name);
                    painter.setFont(cellFont);
                    y = 45;
                }
                int x = 0;
                for (int c = col; c < end; ++c) {
                    int w = sheet.widths.value(c, 118);
                    QRect rect(x, y, w, height);
                    painter.setPen(QColor("#c8cdd5"));
                    painter.drawRect(rect);
                    painter.setPen(Qt::black);
                    painter.drawText(rect.adjusted(4, 0, -4, 0), flags, sheet.at(row, c));
                    x += w;
                }
                y += height;
            }
            col = end;
        }
    }
    require(page > 0 && painter.end() && out.error() == QFile::NoError, "Нет данных для печати.");
}

class Source {
    Document doc{nullptr, g_object_unref};
    PdfPtr djvu;
    bool lowRes = false;

public:
    int count;
    explicit Source(const PrintFile &file) {
        QFileInfo info(file.rendered);
        require(info.isFile() && file.size == info.size() &&
                    file.modified == info.lastModified().toMSecsSinceEpoch(),
                "Файл изменился. Добавьте его заново.");
        if (file.djvu) {
            djvu = Pdf::loadDjvu(file.rendered);
            count = djvu->sizes.size();
            return;
        }
        const auto uri = QUrl::fromLocalFile(file.rendered).toEncoded();
        doc.reset(poppler_document_new_from_file(uri.constData(), nullptr, nullptr));
        require(bool(doc), "Не удалось прочитать PDF. Проверьте файл и защиту паролем.");
        auto permissions = poppler_document_get_permissions(doc.get());
        require(permissions & POPPLER_PERMISSIONS_OK_TO_PRINT, "Печать запрещена владельцем PDF.");
        lowRes = !(permissions & POPPLER_PERMISSIONS_OK_TO_PRINT_HIGH_RESOLUTION);
        count = poppler_document_get_n_pages(doc.get());
        require(count > 0 && count <= 10000, "Допустимо от 1 до 10 000 страниц в документе.");
    }

    QSizeF size(int index) const {
        require(index >= 0 && index < count, "Страница недоступна.");
        if (djvu)
            return djvu->sizes.at(index);
        Page page(poppler_document_get_page(doc.get(), index), g_object_unref);
        require(bool(page), "Не удалось прочитать страницу.");
        double w = 0, h = 0;
        poppler_page_get_size(page.get(), &w, &h);
        require(w >= 1 && h >= 1 && w <= 20000 && h <= 20000, "Недопустимый размер страницы.");
        return {w, h};
    }

    void draw(cairo_t *cr, int index, QSizeF size, bool mono, bool preview) const {
        Page page(doc ? poppler_document_get_page(doc.get(), index) : nullptr, g_object_unref);
        require(page || djvu, "Ошибка чтения страницы.");
        if (page && !lowRes && !mono) {
            poppler_page_render_for_printing(page.get(), cr);
            return;
        }
        const double factor = qMin(
            (lowRes    ? 150.
             : preview ? 110.
                       : 300.) /
                72.,
            qMin(16000. / qMax(size.width(), size.height()), qSqrt(8e6 / (size.width() * size.height()))));
        QImage image;
        if (djvu) {
            image = djvu->renderDjvu(index, qMax(1, qRound(size.width() * factor)))
                        .convertToFormat(QImage::Format_RGB32);
        } else {
            image = QImage((size * factor).toSize().expandedTo(QSize(1, 1)), QImage::Format_RGB32);
            image.fill(Qt::white);
            auto raster = surfaceFor(image);
            Context ctx(cairo_create(raster.get()), cairo_destroy);
            cairo_scale(ctx.get(), factor, factor);
            poppler_page_render_for_printing(page.get(), ctx.get());
            require(cairo_status(ctx.get()) == CAIRO_STATUS_SUCCESS, "Ошибка растеризации PDF.");
            cairo_surface_flush(raster.get());
        }
        if (mono)
            image = image.convertToFormat(QImage::Format_Grayscale8).convertToFormat(QImage::Format_RGB32);
        auto raster = surfaceFor(image);
        cairo_scale(cr, size.width() / image.width(), size.height() / image.height());
        cairo_set_source_surface(cr, raster.get(), 0, 0);
        cairo_paint(cr);
        // A PDF surface can defer playback until show_page. Snapshot before QImage releases its pixels.
        cairo_surface_finish(raster.get());
    }
};

QSizeF paperSize(const PrintOptions &settings, QSizeF original) {
    QSizeF mm(210, 297);
    if (settings.paper == "A3")
        mm = {297, 420};
    if (settings.paper == "A5")
        mm = {148, 210};
    if (settings.paper == "Letter")
        mm = {215.9, 279.4};
    if (settings.paper == "Legal")
        mm = {215.9, 355.6};
    if (settings.orientation == 2 || (settings.orientation == 0 && original.width() > original.height()))
        mm.transpose();
    return mm * (72. / 25.4);
}

void compose(cairo_surface_t *surface, const Source &source, int index, QSizeF original, QSizeF paper,
             const PrintOptions &options, double previewScale = 0) {
    Context ctx(cairo_create(surface), cairo_destroy);
    auto cr = ctx.get();
    if (previewScale > 0)
        cairo_scale(cr, previewScale, previewScale);
    cairo_set_source_rgb(cr, 1, 1, 1);
    cairo_paint(cr);
    const double margin = 5 * 72. / 25.4;
    const auto fit = qMin((paper.width() - margin * 2) / original.width(),
                          (paper.height() - margin * 2) / original.height());
    const double scale = options.originalSize ? 1 : fit;
    cairo_translate(cr, (paper.width() - original.width() * scale) / 2,
                    (paper.height() - original.height() * scale) / 2);
    cairo_scale(cr, scale, scale);
    cairo_rectangle(cr, 0, 0, original.width(), original.height());
    cairo_clip(cr);
    source.draw(cr, index, original, options.mono, previewScale > 0);
    require(cairo_status(cr) == CAIRO_STATUS_SUCCESS, "Не удалось сформировать страницу.");
    if (!previewScale)
        cairo_show_page(cr);
    cairo_surface_flush(surface);
    require(cairo_surface_status(surface) == CAIRO_STATUS_SUCCESS, "Ошибка записи страницы.");
}

int submit(const PrintOptions &options, const QString &file, const QString &title) {
    cups_option_t *args = nullptr;
    int total = 0;
    auto add = [&](const char *name, QByteArray value) {
        total = cupsAddOption(name, value.constData(), total, &args);
    };
    add("copies", QByteArray::number(options.copies));
    add("Collate", "True");
    add("media", options.paper.toLatin1());
    add("sides", options.sides == 1   ? "two-sided-long-edge"
                 : options.sides == 2 ? "two-sided-short-edge"
                                      : "one-sided");
    add("print-color-mode", options.mono ? "monochrome" : "color");
    add("print-scaling", "none");
    add("document-format", "application/pdf");
    auto id = cupsPrintFile(options.printer.toUtf8(), QFile::encodeName(file), title.toUtf8(), total, args);
    cupsFreeOptions(total, args);
    require(id > 0, "CUPS не принял задание. " + QString::fromUtf8(cupsLastErrorString()));
    return id;
}
} // namespace

PrintFile preparePrint(const QString &path, Options options, const QByteArray &current) {
    PrintFile file;
    file.path = QFileInfo(path).absoluteFilePath();
    try {
        const auto type = formatOf(path);
        require(type && options.enabled.contains(type->ext), "Формат отключён или не поддерживается.");
        file.djvu = type->route == Route::Djvu;
        file.rendered = file.path;
        if (!type->direct()) {
            file.temporary = std::make_shared<QTemporaryDir>(QDir::tempPath() + "/red-print-XXXXXX");
            require(file.temporary->isValid(), "Не удалось создать временную папку.");
            file.rendered = file.temporary->filePath("print.pdf");
            options.destination = Destination::Internal;
            options.quick.clear();
            options.useCache = false;
            Result result;
            if (current.isEmpty())
                result = convert(path, options);
            else
                result.pdf = current;
            require(result.error.isEmpty(), result.error);
            if (result.preview)
                printGrid(*result.preview, file.rendered);
            else
                require(writePrivate(file.rendered, result.pdf), "Не удалось подготовить временную копию.");
        }
        QFileInfo info(file.rendered);
        file.size = info.size();
        file.modified = info.lastModified().toMSecsSinceEpoch();
        file.count = Source(file).count;
    } catch (const QString &error) {
        file.error = error;
    } catch (const std::exception &) {
        file.error = "Недостаточно ресурсов для подготовки документа.";
    }
    return file;
}

QImage printPreview(const PrintFile &file, int index, const PrintOptions &settings, QString &error) {
    try {
        Source src(file);
        auto size = src.size(index);
        auto paper = paperSize(settings, size);
        double factor = 1080. / qMax(paper.width(), paper.height());
        QImage pixels((paper * factor).toSize(), QImage::Format_RGB32);
        auto surface = surfaceFor(pixels);
        compose(surface.get(), src, index, size, paper, settings, factor);
        return pixels;
    } catch (const QString &message) {
        error = message;
    } catch (const std::exception &) {
        error = "Не удалось показать страницу.";
    }
    return {};
}

PrintResult printQueue(const QVector<PrintFile> &queue, const PrintOptions &settings,
                       const ProgressPtr &progress) {
    PrintResult result;
    try {
        require(!queue.isEmpty(), "Добавьте документ.");
        QTemporaryDir tmp(QDir::tempPath() + "/red-job-XXXXXX");
        const bool toFile = settings.printer.isEmpty();
        require(toFile ? !settings.output.isEmpty() : tmp.isValid(), "Не выбрано место сохранения.");
        QString dest = toFile ? settings.output : tmp.filePath("job.pdf");
        for (const auto &file : queue)
            require(QFileInfo(dest) != QFileInfo(file.path),
                    "Выберите другое имя, чтобы сохранить исходный документ.");
        QSaveFile out(dest);
        require(out.open(QIODevice::WriteOnly) && out.setPermissions(QFile::ReadOwner | QFile::WriteOwner),
                "Не удалось открыть файл для записи.");
        auto write = [](void *closure, const unsigned char *data, unsigned length) -> cairo_status_t {
            auto device = static_cast<QIODevice *>(closure);
            return device->write(reinterpret_cast<const char *>(data), length) == length
                       ? CAIRO_STATUS_SUCCESS
                       : CAIRO_STATUS_WRITE_ERROR;
        };
        Surface surface(cairo_pdf_surface_create_for_stream(write, static_cast<QIODevice *>(&out), 595, 842),
                        cairo_surface_destroy);
        for (const auto &file : queue) {
            require(file.error.isEmpty(), file.error);
            auto pages = printPages(file.range, file.count);
            require(!pages.isEmpty(), "Проверьте страницы файла «" + QFileInfo(file.path).fileName() + "».");
            if (!toFile && settings.sides && result.pages % 2) {
                cairo_surface_show_page(surface.get());
                ++result.pages;
            }
            Source source(file);
            for (int page : pages) {
                require(progress->phase == PrintProgress::Working, "Печать отменена.");
                auto size = source.size(page);
                auto paper = paperSize(settings, size);
                cairo_pdf_surface_set_size(surface.get(), paper.width(), paper.height());
                compose(surface.get(), source, page, size, paper, settings);
                ++result.pages;
                ++progress->done;
            }
        }
        cairo_surface_finish(surface.get());
        require(cairo_surface_status(surface.get()) == CAIRO_STATUS_SUCCESS, "Ошибка записи PDF.");
        surface.reset();
        int work = PrintProgress::Working;
        require(progress->phase.compare_exchange_strong(work, PrintProgress::Sending), "Печать отменена.");
        require(out.commit(), "Не удалось завершить запись PDF.");
        if (!toFile) {
            const QString title = queue.size() == 1 ? QFileInfo(queue.first().path).fileName()
                                                    : QString("Red — документов: %1").arg(queue.size());
            result.job = submit(settings, dest, title);
        }
    } catch (const QString &error) {
        result.error = error;
    } catch (const std::exception &) {
        result.error = "Не удалось подготовить задание печати.";
    }
    return result;
}
} // namespace Red
