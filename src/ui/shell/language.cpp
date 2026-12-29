#include "language.h"

#include <QCoreApplication>
#include <QDir>
#include <QGuiApplication>
#include <QFile>
#include <QFont>
#include <QFontDatabase>
#include <QHash>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLibraryInfo>
#include <QLocale>
#include <QSettings>
#include <QTranslator>

namespace tram::shell {
namespace {
class Texts : public QTranslator {  // by the English text alone: the same word reads the same everywhere
 public:
  Texts(const QString& code, QObject* parent) : QTranslator(parent) {
    QFile f(":/lang/" + code + ".json");
    if (!f.open(QIODevice::ReadOnly)) return;
    const QJsonObject o = QJsonDocument::fromJson(f.readAll()).object();
    for (auto it = o.begin(); it != o.end(); ++it) by_.insert(it.key().toUtf8(), it.value().toString());
  }
  bool isEmpty() const override { return by_.isEmpty(); }
  QString translate(const char*, const char* text, const char*, int) const override { return by_.value(QByteArray::fromRawData(text, qstrlen(text))); }

 private:
  QHash<QByteArray, QString> by_;
};
}  // namespace

QStringList languages() {
  QStringList l{"en"};
  for (const QString& f : QDir(":/lang").entryList({"*.json"}, QDir::Files, QDir::Name)) l << f.chopped(5);
  return l;
}

QString languageFor(const QStringList& wanted) {
  const QStringList have = languages();
  for (QString w : wanted) {
    w.replace('-', '_');
    for (; !w.isEmpty(); w.truncate(std::max<qsizetype>(0, w.lastIndexOf('_')))) if (have.contains(w)) return w;  // zh_Hant_TW, zh_Hant, zh
  }
  return "en";
}

QString useLanguage(QString code) {
  if (code.isEmpty()) code = QSettings().value("view/language").toString();
  if (!languages().contains(code)) code = languageFor(QLocale::system().uiLanguages());
  static QList<QTranslator*> in;
  for (QTranslator* t : in) { QCoreApplication::removeTranslator(t); delete t; }
  in.clear();
  QGuiApplication::setLayoutDirection(Qt::LeftToRight);  // also in Arabic: time runs to the right in the timeline, and the console with it
  if (QLocale().zeroDigit() != "0") QLocale::setDefault(QLocale::c());  // bars, times and levels are drawn with 0-9: the number fields too
  if (code == "bn" && QFontDatabase::hasFamily("Noto Sans")) {  // the system font for it is taller than a number field: numbers in the plain one
    QFont f = QGuiApplication::font();
    if (const QString was = f.family(); was.startsWith("Noto") && was != "Noto Sans") { f.setFamilies({"Noto Sans", was}); QGuiApplication::setFont(f); }
  }
  if (code == "en") return code;
  auto* qt = new QTranslator(qApp);  // the buttons and dialogs of Qt
  if (qt->load(":/lang/qtbase_" + code + ".qm") || qt->load("qtbase_" + code, QLibraryInfo::path(QLibraryInfo::TranslationsPath))) { QCoreApplication::installTranslator(qt); in << qt; } else delete qt;
  auto* own = new Texts(code, qApp);
  QCoreApplication::installTranslator(own);
  in << own;
  return code;
}
}  // namespace tram::shell
