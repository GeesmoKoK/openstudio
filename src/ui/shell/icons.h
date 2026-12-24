// Our own line icons, drawn on a 24 unit grid, plus the application style sheet.
#pragma once
#include <QIcon>
#include <QString>

namespace tram::shell {
QIcon icon(const QString& name);
QString styleSheet();
}  // namespace tram::shell
