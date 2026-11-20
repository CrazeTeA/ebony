#include "MainWindow.hpp"
#include "Theme.hpp"
#include <QApplication>
#include <QCommandLineParser>
#include <QGuiApplication>
#include <QStyleFactory>

int main(int argc, char *argv[]) {
  QApplication app(argc, argv);
  app.setOrganizationName(QStringLiteral("ebony")); // QSettings -> ~/.config/ebony/ebony.conf
  app.setApplicationName(QStringLiteral("ebony"));
  app.setApplicationDisplayName(QStringLiteral("Ebony")); // заголовок окна
  app.setApplicationVersion(QStringLiteral(EBONY_VERSION)); // версия из CMake
  QGuiApplication::setDesktopFileName(QStringLiteral("ebony")); // app_id на Wayland

  QCommandLineParser parser;
  parser.setApplicationDescription(QStringLiteral("Ebony: keyboard-first file manager"));
  parser.addHelpOption();
  parser.addVersionOption(); // ebony --version
  parser.process(app);

  app.setStyle(QStyleFactory::create(QStringLiteral("Fusion")));

  // Темы: загрузка папки ~/.config/ebony/themes, применение сохранённой, палитра приложения.
  mango::theme::ThemeManager::instance().init();

  MainWindow w;
  w.show();
  return app.exec();
}