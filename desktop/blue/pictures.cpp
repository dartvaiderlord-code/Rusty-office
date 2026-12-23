#include "pictures.h"

namespace pictures {
namespace {
// Preserve the document size between Blue windows, while still publishing
// real image data to the system clipboard. A resource URL is never exported.
struct ImageMime : QMimeData {
    QSize extent;
};
}

bool available(const QMimeData *data) {
    return data && (data->hasImage() || data->hasFormat("image/png") || data->hasFormat("image/jpeg"));
}

Source fromClipboard(const QMimeData *data) {
    if (!available(data))
        throw QString("Скопируйте изображение или снимок экрана в буфер обмена.");
    Source result;
    if (auto local = dynamic_cast<const ImageMime *>(data))
        result.extent = local->extent;
    // Prefer encoded data when available, so the file decoder can check
    // dimensions and byte count before allocating the raster.
    for (auto mime : {"image/png", "image/jpeg"}) {
        if (data->hasFormat(mime)) {
            result.encoded = data->data(mime);
            if (!result.encoded.isEmpty())
                return result;
        }
    }
    auto value = data->imageData();
    result.pixels = qvariant_cast<QImage>(value);
    if (result.pixels.isNull() && value.canConvert<QPixmap>())
        result.pixels = qvariant_cast<QPixmap>(value).toImage();
    if (result.pixels.isNull())
        throw QString("Не удалось получить изображение из буфера обмена.");
    if (!result.extent.isValid())
        result.extent = result.pixels.size() / qMax(1., result.pixels.devicePixelRatio());
    return result;
}

Source fromSelection(const QTextCursor &cursor) {
    if (cursor.isNull() || cursor.selectionEnd() - cursor.selectionStart() != 1 ||
        !cursor.charFormat().isImageFormat())
        return {};
    auto fmt = cursor.charFormat().toImageFormat();
    if (!fmt.name().startsWith("blue-picture:/"))
        return {};
    Source result;
    result.pixels = cursor.document()->resource(QTextDocument::ImageResource, QUrl(fmt.name())).value<QImage>();
    result.extent = QSize(qMax(1, qRound(fmt.width())), qMax(1, qRound(fmt.height())));
    return result;
}

QMimeData *copy(const QTextCursor &cursor) {
    const auto source = fromSelection(cursor);
    const auto &image = source.pixels;
    if (image.isNull())
        return nullptr;
    auto mime = new ImageMime;
    mime->extent = source.extent;
    // Strip any producer-specific text and orientation metadata.
    QImage view(image.constBits(), image.width(), image.height(), image.bytesPerLine(), image.format());
    mime->setImageData(view.copy());
    return mime;
}

QSize fit(QSize size, QSize bounds) {
    if (size.width() > bounds.width() || size.height() > bounds.height())
        size.scale(bounds, Qt::KeepAspectRatio);
    return size.expandedTo({1, 1});
}

std::optional<Source> edit(QWidget *parent, Source source, QSize bounds) {
    if (source.pixels.isNull())
        return {};
    QDialog dialog(parent);
    dialog.setWindowTitle("Формат рисунка");
    auto body = new QVBoxLayout(&dialog);
    auto top = new QHBoxLayout;
    body->addLayout(top);
    auto left = new QVBoxLayout;
    top->addLayout(left);
    auto preview = new QLabel;
    preview->setFixedSize(260, 200);
    preview->setFrameShape(QFrame::StyledPanel);
    preview->setAlignment(Qt::AlignCenter);
    left->addWidget(preview);
    auto resolution = new QLabel;
    resolution->setAlignment(Qt::AlignCenter);
    left->addWidget(resolution);
    auto tip = new QLabel("Рисунок закреплён в строке. Перетащите его мышью в нужное место текста. "
                          "Удерживайте Ctrl для копирования.");
    tip->setWordWrap(true);
    tip->setFixedWidth(260);
    left->addWidget(tip);
    auto actions = new QGridLayout;
    left->addLayout(actions);
    auto turnLeft = new QPushButton("Влево на 90°"), turnRight = new QPushButton("Вправо на 90°");
    auto horizontal = new QPushButton("Отразить по горизонтали");
    auto vertical = new QPushButton("Отразить по вертикали");
    actions->addWidget(turnLeft, 0, 0);
    actions->addWidget(turnRight, 0, 1);
    actions->addWidget(horizontal, 1, 0, 1, 2);
    actions->addWidget(vertical, 2, 0, 1, 2);
    auto right = new QVBoxLayout;
    top->addLayout(right);
    auto sizeBox = new QGroupBox("Размер на странице");
    right->addWidget(sizeBox);
    auto grid = new QFormLayout(sizeBox);
    auto spin = [](QString name, int min, int max) {
        auto box = new QSpinBox;
        box->setObjectName(name);
        box->setRange(min, max);
        box->setSuffix(" пкс");
        box->setKeyboardTracking(false);
        return box;
    };
    auto width = spin("pictureWidth", 1, bounds.width());
    auto height = spin("pictureHeight", 1, bounds.height());
    auto locked = new QCheckBox("Сохранять пропорции");
    locked->setObjectName("pictureLock");
    locked->setChecked(true);
    auto dimensions = [&](QString label, QSpinBox *pixels, QString name) {
        auto row = new QHBoxLayout;
        auto cm = new QDoubleSpinBox;
        cm->setObjectName(name);
        cm->setLocale(QLocale(QLocale::Russian));
        cm->setRange(.03, pixels->maximum() * 2.54 / 96.);
        cm->setSuffix(" см");
        cm->setSingleStep(.1);
        cm->setKeyboardTracking(false);
        row->addWidget(cm);
        row->addWidget(pixels);
        grid->addRow(label, row);
        return cm;
    };
    auto widthCm = dimensions("Ширина", width, "pictureWidthCm");
    auto heightCm = dimensions("Высота", height, "pictureHeightCm");
    auto scale = new QDoubleSpinBox;
    scale->setObjectName("pictureScale");
    scale->setLocale(QLocale(QLocale::Russian));
    scale->setRange(.01, 320000.);
    scale->setSingleStep(5.);
    scale->setKeyboardTracking(false);
    scale->setSuffix(" %");
    scale->setToolTip("Масштаб относительно ширины рисунка после обрезки");
    grid->addRow("Масштаб", scale);
    grid->addRow(locked);
    auto original = new QPushButton("Исходный размер");
    auto full = new QPushButton("По ширине страницы");
    grid->addRow(original);
    grid->addRow(full);
    auto paragraph = new QComboBox;
    paragraph->setObjectName("pictureAlignment");
    paragraph->addItems({"Не менять", "По левому краю", "По центру", "По правому краю"});
    paragraph->setToolTip("Рисунок закреплён в строке. Выравнивание относится ко всему абзацу.");
    grid->addRow("Абзац", paragraph);
    auto cropBox = new QGroupBox("Обрезать края оригинала");
    right->addWidget(cropBox);
    auto cropGrid = new QFormLayout(cropBox);
    auto west = spin("cropLeft", 0, 0), east = spin("cropRight", 0, 0);
    auto north = spin("cropTop", 0, 0), south = spin("cropBottom", 0, 0);
    cropGrid->addRow("Слева", west);
    cropGrid->addRow("Справа", east);
    cropGrid->addRow("Сверху", north);
    cropGrid->addRow("Снизу", south);
    right->addStretch();
    auto buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel | QDialogButtonBox::Reset);
    body->addWidget(buttons);
    buttons->button(QDialogButtonBox::Ok)->setDefault(true);

    auto image = source.pixels;
    QSizeF proportions = source.extent;
    bool updating = false;
    auto region = [&] {
        return image.rect().adjusted(west->value(), north->value(), -east->value(), -south->value());
    };
    auto update = [&] {
        auto area = region();
        QSignalBlocker first(widthCm), second(heightCm), third(scale);
        widthCm->setValue(width->value() * 2.54 / 96.);
        heightCm->setValue(height->value() * 2.54 / 96.);
        scale->setMaximum(bounds.width() * 100. / area.width());
        scale->setValue(width->value() * 100. / area.width());
        auto display = QSize(width->value(), height->value());
        display.scale(preview->size() - QSize(14, 14), Qt::KeepAspectRatio);
        QPixmap pixmap(display.expandedTo({1, 1}));
        pixmap.fill(Qt::transparent);
        QPainter painter(&pixmap);
        painter.setRenderHint(QPainter::SmoothPixmapTransform);
        painter.drawImage(pixmap.rect(), image, area);
        painter.end();
        preview->setPixmap(pixmap);
        auto caption = area == image.rect() ? "Оригинал" : "После обрезки";
        resolution->setText(QString("%1   %2 × %3 пкс").arg(caption).arg(area.width()).arg(area.height()));
    };
    auto setSize = [&](QSize size) {
        size = fit(size, bounds);
        QSignalBlocker first(width), second(height);
        width->setValue(size.width());
        height->setValue(size.height());
        update();
    };
    auto crop = [&] {
        if (updating)
            return;
        west->setMaximum(image.width() - east->value() - 1);
        east->setMaximum(image.width() - west->value() - 1);
        north->setMaximum(image.height() - south->value() - 1);
        south->setMaximum(image.height() - north->value() - 1);
        proportions = region().size();
        if (locked->isChecked())
            setSize(proportions.scaled(width->value(), bounds.height(), Qt::KeepAspectRatio).toSize());
        else
            update();
    };
    auto resetCrop = [&] {
        updating = true;
        for (auto box : {west, east, north, south})
            box->setValue(0);
        updating = false;
        crop();
    };
    auto reset = [&] {
        image = source.pixels;
        locked->setChecked(true);
        paragraph->setCurrentIndex(0);
        resetCrop();
        proportions = source.extent;
        setSize(source.extent);
    };
    reset();
    auto changeSize = [&](bool horizontal) {
        if (!locked->isChecked())
            update();
        else {
            auto ratio = proportions.height() / proportions.width();
            if (horizontal)
                setSize({width->value(), qRound(width->value() * ratio)});
            else
                setSize({qRound(height->value() / ratio), height->value()});
        }
    };
    QObject::connect(width, qOverload<int>(&QSpinBox::valueChanged), &dialog, [&] { changeSize(true); });
    QObject::connect(height, qOverload<int>(&QSpinBox::valueChanged), &dialog, [&] { changeSize(false); });
    auto metric = [&](QDoubleSpinBox *field, QSpinBox *pixels) {
        QObject::connect(field, qOverload<double>(&QDoubleSpinBox::valueChanged), &dialog, [&, pixels](double cm) {
            pixels->setValue(qRound(cm * 96. / 2.54));
            update();
        });
    };
    metric(widthCm, width);
    metric(heightCm, height);
    QObject::connect(scale, qOverload<double>(&QDoubleSpinBox::valueChanged), &dialog, [&](double percent) {
        width->setValue(qRound(region().width() * percent / 100.));
        update();
    });
    QObject::connect(locked, &QCheckBox::toggled, &dialog, [&](bool on) {
        scale->setEnabled(on);
        if (on)
            proportions = QSize(width->value(), height->value());
    });
    QObject::connect(original, &QPushButton::clicked, &dialog, [&] {
        proportions = region().size();
        setSize(region().size());
    });
    QObject::connect(full, &QPushButton::clicked, &dialog, [&] {
        setSize(proportions.scaled(bounds, Qt::KeepAspectRatio).toSize());
    });
    for (auto box : {west, east, north, south})
        QObject::connect(box, qOverload<int>(&QSpinBox::valueChanged), &dialog, crop);
    auto transform = [&](int angle, bool flipX = false) {
        auto size = QSize(width->value(), height->value());
        image = image.copy(region());
        if (angle) {
            image = image.transformed(QTransform().rotate(angle));
            size.transpose();
        } else {
            image = image.mirrored(flipX, !flipX);
        }
        resetCrop();
        proportions = size;
        setSize(size);
    };
    turnRight->setObjectName("rotateRight");
    QObject::connect(turnLeft, &QPushButton::clicked, &dialog, [&] { transform(-90); });
    QObject::connect(turnRight, &QPushButton::clicked, &dialog, [&] { transform(90); });
    QObject::connect(horizontal, &QPushButton::clicked, &dialog, [&] { transform(0, true); });
    QObject::connect(vertical, &QPushButton::clicked, &dialog, [&] { transform(0); });
    QObject::connect(buttons->button(QDialogButtonBox::Reset), &QPushButton::clicked, &dialog, reset);
    QObject::connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    QObject::connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    if (dialog.exec() != QDialog::Accepted)
        return {};
    if (paragraph->currentIndex() > 0)
        source.paragraphAlignment = QVector<Qt::Alignment>{Qt::AlignLeft, Qt::AlignHCenter, Qt::AlignRight}
                                        .at(paragraph->currentIndex() - 1);
    source.extent = {width->value(), height->value()};
    source.pixels = region() == image.rect() ? image : image.copy(region());
    return source;
}
} // namespace pictures
