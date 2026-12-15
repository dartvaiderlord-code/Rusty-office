#include <gsf/gsf.h>
#include "quickdata.h"
#include <QtEndian>

namespace Red {
namespace {
// Read text atoms only inside slide containers and their drawing textboxes.
// Master slides, speaker notes, pictures and embedded objects are not opened.
void readRecords(const uchar *p, qsizetype length, int depth, QStringList &slides, QString *text) {
    if (depth > 32)
        return;
    while (length >= 8) {
        const quint16 version = qFromLittleEndian<quint16>(p) & 15;
        const quint16 tag = qFromLittleEndian<quint16>(p + 2);
        const quint32 size = qFromLittleEndian<quint32>(p + 4);
        length -= 8;
        p += 8;
        if (size > quint64(length))
            break;
        if (!depth && tag == 1006) {
            QString slide;
            readRecords(p, size, depth + 1, slides, &slide);
            slides << slide.trimmed();
            if (slides.size() > 10000)
                throw QString("Больше 10 000 слайдов.");
        } else if (text && (version == 15 || tag == 0xf00d)) {
            readRecords(p, size, depth + 1, slides, text);
        } else if (text && (tag == 4000 || tag == 4008)) {
            QString value = tag == 4000 ? QTextCodec::codecForName("UTF-16LE")
                                              ->toUnicode(reinterpret_cast<const char *>(p), int(size))
                                        : QString::fromLatin1(reinterpret_cast<const char *>(p), int(size));
            if (!value.trimmed().isEmpty())
                *text += value.replace('\r', '\n') + "\n";
        }
        p += size;
        length -= size;
    }
}
} // namespace
QString readBinarySlides(const QByteArray &bytes) {
    static const auto init = []() {
        gsf_init();
        return true;
    }();
    Q_UNUSED(init)
    using Input = std::unique_ptr<GsfInput, decltype(&g_object_unref)>;
    Input file(gsf_input_memory_new(reinterpret_cast<const guint8 *>(bytes.constData()), bytes.size(), false),
               g_object_unref);
    if (!file)
        return {};
    std::unique_ptr<GsfInfile, decltype(&g_object_unref)> ole(gsf_infile_msole_new(file.get(), nullptr),
                                                              g_object_unref);
    if (!ole)
        return {};
    Input stream(gsf_infile_child_by_name(ole.get(), "PowerPoint Document"), g_object_unref);
    if (!stream)
        return {};
    auto size = gsf_input_size(stream.get());
    if (size < 8 || size > bytes.size())
        return {};
    const auto data = gsf_input_read(stream.get(), size, nullptr);
    if (!data)
        return {};
    QStringList slides;
    readRecords(data, size, 0, slides, nullptr);
    QString result;
    for (int i = 0; i < slides.size(); ++i)
        if (!slides[i].isEmpty())
            result += QString("Слайд %1\n%2\n\n").arg(i + 1).arg(slides[i]);
    return result;
}
} // namespace Red
