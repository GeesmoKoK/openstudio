// Our own line icons, drawn on a 24 unit grid, plus the application style sheet.
#pragma once
#include <QIcon>
#include <QString>

namespace tram::shell {
enum Lit { Solid, Tint, Always };  // checked: dark on orange, orange on a tint of it, or dark at all times
QIcon icon(const QString& name, Lit how = Solid);
QString styleSheet();
}  // namespace tram::shell
