#include <QApplication>
#include <QDialog>
#include <QCommandLineParser>
#include <QElapsedTimer>
#include <QSettings>
#include <QStyleFactory>
#include <cstdio>
#include <cstring>
#include "ui/shell/icons.h"
#include "ui/shell/language.h"
#include "ui/shell/main_window.h"
#include "ui/theme.h"

int main(int argc, char** argv) {
#if !defined(_WIN32) && !defined(__APPLE__)  // those two always have a display, and their packages carry only its own plug-in
  for (int i = 1; i < argc; ++i) if (!std::strncmp(argv[i], "--screenshot", 12)) qputenv("QT_QPA_PLATFORM", "offscreen");
#endif
  QApplication app(argc, argv);
  QApplication::setOrganizationName("OpenStudio");
  QApplication::setApplicationName("openstudio");
  QApplication::setApplicationVersion(OPENSTUDIO_VERSION);
  QGuiApplication::setDesktopFileName("openstudio");
  QApplication::setStyle(QStyleFactory::create("Fusion"));
  QPalette dark(tram::theme::panel);
  dark.setColor(QPalette::Highlight, tram::theme::accent);
  QApplication::setPalette(dark);  // windows of their own, such as a detached mixer
  app.setStyleSheet(tram::shell::styleSheet());

  QCommandLineParser cli;
  cli.setApplicationDescription("OpenStudio, a digital audio workstation");
  cli.addHelpOption();
  cli.addVersionOption();
  cli.addPositionalArgument("session", "Session, MIDI or audio file to open", "[session]");
  const QCommandLineOption shot("screenshot", "Render the window to a PNG file without a display, then exit.", "png"),
      size("size", "Window size for --screenshot.", "WxH", "1480x900"), run("run", "Commands to run before the screenshot.", "id,id");
  cli.addOptions({shot, size, run});
  cli.process(app);
  const bool headless = cli.isSet(shot);
  tram::shell::useLanguage();

  tram::shell::MainWindow w({headless});
  bool ok = true;
  if (!cli.positionalArguments().isEmpty()) for (const QString& f : cli.positionalArguments()) ok = w.openPath(f) && ok;
  if (cli.positionalArguments().isEmpty() || !headless) w.begin(!cli.positionalArguments().isEmpty());
  if (!headless) { w.show(); return app.exec(); }

  const QStringList wh = cli.value(size).split('x');
  w.setAttribute(Qt::WA_DontShowOnScreen);
  w.resize(std::max(400, wh.value(0).toInt()), std::max(300, wh.value(1).toInt()));
  w.show();
  auto settle = [&](int minMs) { QElapsedTimer t; t.start(); while (t.elapsed() < minMs || (!w.idle() && t.elapsed() < 20000)) QApplication::processEvents(QEventLoop::AllEvents, 20); };
  settle(150);
  for (const QString& id : cli.value(run).split(',', Qt::SkipEmptyParts)) if (!w.context()->run(id.trimmed())) { std::fprintf(stderr, "unknown command: %s\n", qPrintable(id)); ok = false; }
  if (!cli.positionalArguments().isEmpty()) w.context()->run("view.zoomFit");
  settle(250);
  QWidget* shown = &w;  // or the dialog that a command opened over it
  for (QWidget* t : QApplication::topLevelWidgets()) if (t->isVisible() && qobject_cast<QDialog*>(t)) shown = t;
  if (!shown->grab().save(cli.value(shot), "PNG")) { std::fprintf(stderr, "cannot write %s\n", qPrintable(cli.value(shot))); return 1; }
  return ok ? 0 : 1;
}
