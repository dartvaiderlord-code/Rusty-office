#pragma once
#include <QtWidgets>

namespace Red {
enum class Theme { System, Light, Dark };
Theme preferredTheme();
void initTheme(QApplication &app);
void applyTheme(Theme theme);
bool darkMode();
QIcon icon(const QString &name, const QString &color = {});
} // namespace Red
