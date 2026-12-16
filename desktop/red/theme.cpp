#include <gio/gio.h>
#include "theme.h"
#include <QSvgRenderer>

namespace Red {
namespace {
bool dark = false, applying = false;
Theme mode = Theme::System;
QPalette desktop;
QVector<QPair<GSettings *, QString>> settings;

bool systemDark() {
    auto gtk = qEnvironmentVariable("GTK_THEME");
    if (!gtk.isEmpty())
        return gtk.contains("dark", Qt::CaseInsensitive);
    for (const auto &item : qAsConst(settings)) {
        auto value = g_settings_get_string(item.first, item.second.toLatin1().constData());
        auto preference = QString::fromUtf8(value).toLower();
        g_free(value);
        if (preference.contains("dark") || preference.contains("black"))
            return true;
        if (preference.contains("light"))
            return false;
    }
    return desktop.color(QPalette::Window).lightness() < desktop.color(QPalette::WindowText).lightness();
}

void refresh() {
    if (mode == Theme::System && dark != systemDark())
        applyTheme(mode);
}
void watch(const char *schema, const char *key) {
    auto source = g_settings_schema_source_get_default();
    if (!source)
        return;
    auto entry = g_settings_schema_source_lookup(source, schema, true);
    if (!entry)
        return;
    if (g_settings_schema_has_key(entry, key)) {
        auto prefs = g_settings_new_full(entry, nullptr, nullptr);
        settings.append({prefs, QString::fromLatin1(key)});
        g_signal_connect(
            prefs, (QByteArray("changed::") + key).constData(),
            G_CALLBACK(+[](GSettings *, gchar *, gpointer) { QTimer::singleShot(0, qApp, refresh); }),
            nullptr);
    }
    g_settings_schema_unref(entry);
}

// Qt caches icon pixmaps. Repaint from the original SVG when the palette changes.
class Symbol : public QIconEngine {
    QByteArray svg;
    QString fixed;

public:
    Symbol(QByteArray data, QString color) : svg(std::move(data)), fixed(std::move(color)) {}
    QIconEngine *clone() const override { return new Symbol(svg, fixed); }
    void paint(QPainter *p, const QRect &box, QIcon::Mode state, QIcon::State active) override {
        QString color = fixed;
        if (color.isEmpty()) {
            if (state == QIcon::Disabled)
                color = dark ? "#717c8a" : "#b4bdc8";
            else if (active == QIcon::On)
                color = dark ? "#ffacb7" : "#ae1830";
            else
                color = dark ? "#e1e7f0" : "#394757";
        }
        QSvgRenderer renderer(QByteArray(svg).replace("currentColor", color.toUtf8()));
        renderer.render(p, box);
    }
    QPixmap pixmap(const QSize &size, QIcon::Mode state, QIcon::State active) override {
        QPixmap pix(size);
        pix.fill(Qt::transparent);
        QPainter p(&pix);
        paint(&p, pix.rect(), state, active);
        return pix;
    }
};
} // namespace

QIcon icon(const QString &name, const QString &color) {
    QFile file(":/red/icons/" + name + ".svg");
    if (!file.open(QIODevice::ReadOnly))
        return {};
    return QIcon(new Symbol(file.readAll(), color));
}
bool darkMode() { return dark; }
Theme preferredTheme() { return Theme(qBound(0, QSettings().value("view/theme", 0).toInt(), 2)); }
void initTheme(QApplication &app) {
    desktop = app.palette();
    app.setStyle("Fusion");
    auto session = qEnvironmentVariable("XDG_CURRENT_DESKTOP").toLower();
    if (session.contains("mate"))
        watch("org.mate.interface", "gtk-theme");
    if (!session.contains("kde")) {
        watch("org.gnome.desktop.interface", "color-scheme");
        watch("org.gnome.desktop.interface", "gtk-theme");
    }
    QObject::connect(&app, &QGuiApplication::paletteChanged, &app, [](const QPalette &palette) {
        if (!applying) {
            desktop = palette;
            QTimer::singleShot(0, qApp, refresh);
        }
    });
    QObject::connect(&app, &QCoreApplication::aboutToQuit, [] {
        for (auto item : qAsConst(settings))
            g_object_unref(item.first);
        settings.clear();
    });
    applyTheme(preferredTheme());
}
void applyTheme(Theme theme) {
    QScopedValueRollback<bool> changing(applying, true);
    mode = theme;
    dark = theme == Theme::Dark || (theme == Theme::System && systemDark());
    auto palette = qApp->style()->standardPalette();
    if (dark) {
        for (auto role : {QPalette::WindowText, QPalette::Text, QPalette::ButtonText, QPalette::ToolTipText})
            palette.setColor(role, QColor("#e4e9f1"));
        for (auto role : {QPalette::Base, QPalette::Window, QPalette::Button, QPalette::ToolTipBase})
            palette.setColor(role, QColor("#242932"));
        palette.setColor(QPalette::AlternateBase, QColor("#282f39"));
        palette.setColor(QPalette::Highlight, QColor("#974354"));
        palette.setColor(QPalette::HighlightedText, Qt::white);
        palette.setColor(QPalette::PlaceholderText, QColor("#a1adbd"));
        palette.setColor(QPalette::Disabled, QPalette::Text, QColor("#8994a4"));
    }
    qApp->setPalette(palette);
    QFile style(":/red/style.qss");
    style.open(QIODevice::ReadOnly);
    auto css = style.readAll();
    if (dark) {
        QFile extra(":/red/dark.qss");
        extra.open(QIODevice::ReadOnly);
        css += '\n' + extra.readAll();
    }
    qApp->setStyleSheet(QString::fromUtf8(css));
    for (auto widget : QApplication::topLevelWidgets())
        widget->update();
}
} // namespace Red
