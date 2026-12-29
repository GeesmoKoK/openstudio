// The program in the language of the system: which one is chosen, and that every way to the screen goes through it.
#include <QApplication>
#include <QDialogButtonBox>
#include <QPushButton>
#include <cstdio>
#include <cstdlib>
#include "core/app_context.h"
#include "ui/shell/language.h"

#define CHECK(x) do { if (!(x)) { std::fprintf(stderr, "FAIL %s:%d %s\n", __FILE__, __LINE__, #x); std::exit(1); } } while (0)
using namespace tram;

int main(int argc, char** argv) {
  qputenv("QT_QPA_PLATFORM", "offscreen");
  QApplication app(argc, argv);
  CHECK(shell::languages().contains("es") && shell::languages().contains("ca") && shell::languages()[0] == "en");
  CHECK(shell::languageFor({"ca-ES", "es-ES"}) == "ca");
  CHECK(shell::languageFor({"es-Latn-MX"}) == "es");
  CHECK(shell::languageFor({"tlh", "es"}) == "es");  // the second choice of the user before English
  CHECK(shell::languageFor({"tlh"}) == "en" && shell::languageFor({}) == "en");
  for (const char* c : {"en", "zh", "hi", "es", "fr", "ar", "bn", "pt"}) CHECK(shell::languages().contains(c) && shell::useLanguage(c) == c && (tl("Save session") != "Save session") == (std::string(c) != "en"));
  CHECK(shell::languageFor({"pt-Latn-BR"}) == "pt" && shell::languageFor({"zh-Hans-CN"}) == "zh");
  CHECK(shell::useLanguage("ar") == "ar" && app.layoutDirection() == Qt::LeftToRight);
  CHECK(shell::useLanguage("en") == "en" && tl("Mixer") == "Mixer");
  CHECK(shell::useLanguage("es") == "es");
  CHECK(tl("Mixer") == QString::fromUtf8("Mezclador") && QObject::tr("Cannot create %1").arg("x") == "No se puede crear x");
  CHECK(tl("My own track name") == "My own track name" && tl("").isEmpty());
  AppContext c(nullptr, nullptr);
  c.add({"track.mute", "Track", "Mute track", {}, [] {}});
  CHECK(c.commands["track.mute"].title == "Silenciar pista" && c.commands["track.mute"].group == "Pista");
  CHECK(shell::useLanguage("en") == "en" && tl("Mixer") == "Mixer");
  std::puts("language_test ok");
}
