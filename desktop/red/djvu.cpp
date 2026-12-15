#include "reader.h"
#include <libdjvu/ddjvuapi.h>
#include <libdjvu/miniexp.h>

namespace Red {
// Feed a single local stream. Never resolve external components of an indirect document.
struct Djvu {
    ddjvu_context_t *context = ddjvu_context_create("Red");
    ddjvu_document_t *document = nullptr;
    QVector<ddjvu_pageinfo_t> info;
    ~Djvu() {
        if (document)
            ddjvu_document_release(document);
        if (context)
            ddjvu_context_release(context);
    }
    template <typename Poll> bool wait(Poll poll) {
        QElapsedTimer time;
        time.start();
        while (time.elapsed() < 15000) {
            while (const auto message = ddjvu_message_peek(context)) {
                if (message->m_any.tag == DDJVU_NEWSTREAM && message->m_newstream.streamid != 0)
                    ddjvu_stream_close(document, message->m_newstream.streamid, 1);
                ddjvu_message_pop(context);
            }
            const auto state = poll();
            if (state >= DDJVU_JOB_OK)
                return state == DDJVU_JOB_OK;
            QThread::msleep(2);
        }
        return false;
    }

    QImage render(int page, int width, QSizeF size) {
        auto dispose = [](ddjvu_page_t *p) { ddjvu_page_release(p); };
        std::unique_ptr<ddjvu_page_t, decltype(dispose)> p(ddjvu_page_create_by_pageno(document, page),
                                                           dispose);
        if (!p || !wait([&] { return ddjvu_page_decoding_status(p.get()); }))
            return {};
        const double factor = qMin(width / size.width(), qMin(qSqrt(8e6 / (size.width() * size.height())),
                                                              16000. / qMax(size.width(), size.height())));
        QImage image((size * factor).toSize().expandedTo(QSize(1, 1)), QImage::Format_RGB888);
        if (image.isNull())
            return {};
        std::unique_ptr<ddjvu_format_t, decltype(&ddjvu_format_release)> format(
            ddjvu_format_create(DDJVU_FORMAT_RGB24, 0, nullptr), ddjvu_format_release);
        if (!format)
            return {};
        ddjvu_format_set_row_order(format.get(), 1);
        ddjvu_rect_t rect{0, 0, unsigned(image.width()), unsigned(image.height())};
        if (!ddjvu_page_render(p.get(), DDJVU_RENDER_COLOR, &rect, &rect, format.get(), image.bytesPerLine(),
                               reinterpret_cast<char *>(image.bits())))
            return {};
        return image;
    }
    // Hidden text in DjVu uses bottom-left coordinates, normally one box per word.
    void visit(miniexp_t node, const ddjvu_pageinfo_t &size, TextLayer &layer, int depth) {
        if (!miniexp_consp(node) || depth > 12 || layer.text.size() > 1000000)
            return;
        auto at = [node](int i) { return miniexp_to_int(miniexp_nth(i, node)); };
        auto children = node;
        for (int i = 0; i < 5 && miniexp_consp(children); ++i)
            children = miniexp_cdr(children);
        const double factor = 72. / qMax(1, size.dpi);
        for (; miniexp_consp(children); children = miniexp_cdr(children)) {
            auto obj = miniexp_car(children);
            if (!miniexp_stringp(obj)) {
                visit(obj, size, layer, depth + 1);
                continue;
            }
            auto word = QString::fromUtf8(miniexp_to_str(obj)).trimmed();
            if (word.isEmpty() || word.size() > 1000000)
                continue;
            QRectF box(at(1) * factor, (size.height - double(at(4))) * factor,
                       (double(at(3)) - at(1)) * factor, (double(at(4)) - at(2)) * factor);
            if (box.isEmpty())
                continue;
            if (!layer.glyphs.isEmpty())
                layer.text += qAbs(layer.glyphs.last().box.center().y() - box.center().y()) > box.height() / 2
                                  ? '\n'
                                  : ' ';
            int start = layer.text.size();
            layer.text += word;
            double w = box.width() / word.size();
            for (int i = 0; i < word.size(); ++i)
                layer.glyphs.append({QRectF(box.x() + i * w, box.y(), w, box.height()), start + i, 1, start,
                                     layer.text.size()});
        }
    }
    TextLayer text(int index) {
        TextLayer layer;
        miniexp_t node = miniexp_dummy;
        if (!wait([&] {
                node = ddjvu_document_get_pagetext(document, index, "word");
                return node == miniexp_dummy ? DDJVU_JOB_STARTED : DDJVU_JOB_OK;
            }))
            return layer;
        visit(node, info[index], layer, 0);
        ddjvu_miniexp_release(document, node);
        return layer;
    }
};

PdfPtr Pdf::loadDjvu(const QString &path) {
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly) || file.size() > (256LL << 20) ||
        !file.peek(8).startsWith("AT&TFORM"))
        throw QString("Ожидался файл DjVu размером до 256 МиБ.");
    auto data = std::make_shared<Pdf>();
    auto dj = data->djvu = std::make_shared<Djvu>();
    if (!dj->context || !(dj->document = ddjvu_document_create(dj->context, nullptr, 0)))
        throw QString("Ошибка DjVuLibre.");
    while (!file.atEnd()) {
        auto chunk = file.read(1 << 20);
        if (chunk.isEmpty())
            break;
        ddjvu_stream_write(dj->document, 0, chunk.constData(), chunk.size());
    }
    ddjvu_stream_close(dj->document, 0, 0);
    if (!dj->wait([&] { return ddjvu_document_decoding_status(dj->document); }))
        throw QString("Повреждённый файл DjVu.");
    const auto kind = ddjvu_document_get_type(dj->document);
    int count = ddjvu_document_get_pagenum(dj->document);
    if ((kind != DDJVU_DOCTYPE_SINGLEPAGE && kind != DDJVU_DOCTYPE_BUNDLED) || count < 1 || count > 10000)
        throw QString("Поддерживаются однофайловые документы DjVu до 10 000 страниц.");
    for (int i = 0; i < count; ++i) {
        ddjvu_pageinfo_t info{};
        if (!dj->wait([&] { return ddjvu_document_get_pageinfo(dj->document, i, &info); }) ||
            info.width <= 0 || info.height <= 0 || info.dpi <= 0 ||
            qint64(info.width) * info.height > 150000000)
            throw QString("Не удалось прочитать страницу DjVu.");
        dj->info.append(info);
        auto size = QSizeF(info.width, info.height) * (72. / info.dpi);
        if (qMax(size.width(), size.height()) > 20000)
            throw QString("Недопустимый размер страницы DjVu.");
        data->sizes.append(size);
    }
    return data;
}
QImage Pdf::renderDjvu(int page, int width) const { return djvu->render(page, width, sizes[page]); }
TextLayer Pdf::layer(int page) const {
    return djvu ? djvu->text(page) : TextLayer::extract(document.get(), page);
}
} // namespace Red
