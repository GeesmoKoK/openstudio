// The program speaks the language of the system. src/lang/<code>.json holds {"English text": "translation"}; what is missing stays in English.
#pragma once
#include <QString>
#include <QStringList>
namespace tram::shell {
QStringList languages();                        // codes of the languages there are, English first
QString languageFor(const QStringList& wanted);  // the first of these the program has ("ca-ES", "pt-BR"...), or "en"
QString useLanguage(QString code = {});          // before the first window; empty: what the options or else the system say. Returns the one in use
}  // namespace tram::shell
