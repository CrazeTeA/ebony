#include "MainWindow.hpp"
#include "Theme.hpp"
#include <QApplication>
#include <QCommandLineParser>
#include <QDir>
#include <QFileInfo>
#include <QGuiApplication>
#include <QLocalServer>
#include <QLocalSocket>
#include <QStandardPaths>
#include <QStyleFactory>
#include <QUrl>
#include <memory>
#include "FileManagerService.hpp"

namespace {
// A command line argument (path, relative path, ~, file:// URL) -> absolute local path; "" if unsupported.
QString resolveArg(const QString &arg) {
  if (arg.contains(QStringLiteral("://"))) {
    const QUrl u(arg);
    return u.isLocalFile() ? QDir::cleanPath(u.toLocalFile()) : QString();
  }
  QString p = arg;
  if (p == QStringLiteral("~") || p.startsWith(QStringLiteral("~/"))) {
    p = QDir::homePath() + p.mid(1);
  }
  return QDir::cleanPath(QDir::current().absoluteFilePath(p));
}

// The socket through which a second launch hands its paths to the running window.
QString socketPath() {
  QString dir = QStandardPaths::writableLocation(QStandardPaths::RuntimeLocation);
  if (dir.isEmpty()) {
    dir = QDir::tempPath();
  }
  return dir + QStringLiteral("/ebony.sock");
}
} // namespace

int main(int argc, char *argv[]) {
  QApplication app(argc, argv);
  app.setOrganizationName(QStringLiteral("ebony")); // QSettings -> ~/.config/ebony/ebony.conf
  app.setApplicationName(QStringLiteral("ebony"));
  app.setApplicationDisplayName(QStringLiteral("Ebony")); // window title
  app.setApplicationVersion(QStringLiteral(EBONY_VERSION)); // version from CMake
  QGuiApplication::setDesktopFileName(QStringLiteral("ebony")); // app_id on Wayland

  QCommandLineParser parser;
  parser.setApplicationDescription(QStringLiteral("Ebony: keyboard-first file manager"));
  parser.addHelpOption();
  parser.addVersionOption(); // ebony --version
  parser.addPositionalArgument(QStringLiteral("path"),
                               QStringLiteral("Folder to open (or a file to show in its folder). Several paths open in tabs."),
                               QStringLiteral("[path...]"));
  const QCommandLineOption newInstance({QStringLiteral("n"), QStringLiteral("new-instance")},
                                       QStringLiteral("Do not reuse a running Ebony; open a separate window."));
  parser.addOption(newInstance);
  parser.process(app);

  QStringList paths;
  for (const QString &arg : parser.positionalArguments()) {
    const QString p = resolveArg(arg);
    if (!p.isEmpty() && QFileInfo::exists(p)) {
      paths << p;
    } else {
      qWarning().noquote() << "ebony: cannot open" << arg;
    }
  }

  // A running Ebony takes over the job: the paths are sent to it and this process exits.
  const QString sock = socketPath();
  const bool reuse = !parser.isSet(newInstance);
  if (reuse) {
    QLocalSocket probe;
    probe.connectToServer(sock);
    if (probe.waitForConnected(300)) {
      probe.write(paths.join(QLatin1Char('\n')).toUtf8()); // empty = just bring the window to the front
      probe.flush();
      probe.waitForBytesWritten(500);
      probe.disconnectFromServer();
      if (probe.state() != QLocalSocket::UnconnectedState) {
        probe.waitForDisconnected(500);
      }
      return 0;
    }
  }

  app.setStyle(QStyleFactory::create(QStringLiteral("Fusion")));

  // Themes: load ~/.config/ebony/themes, apply the saved one, application palette.
  mango::theme::ThemeManager::instance().init();

  MainWindow w;
  w.show();
  if (!paths.isEmpty()) {
    w.openPaths(paths, true); // the first path replaces the start folder
  }

  QLocalServer server;
  if (reuse) {
    QLocalServer::removeServer(sock); // a stale socket of a crashed instance
    server.setSocketOptions(QLocalServer::UserAccessOption);
    if (server.listen(sock)) {
      QObject::connect(&server, &QLocalServer::newConnection, &w, [&server, &w] {
        while (QLocalSocket *c = server.nextPendingConnection()) {
          auto buf = std::make_shared<QByteArray>();
          QObject::connect(c, &QLocalSocket::readyRead, c, [c, buf] { buf->append(c->readAll()); });
          QObject::connect(c, &QLocalSocket::disconnected, &w, [c, buf, &w] {
            buf->append(c->readAll());
            w.openPaths(QString::fromUtf8(*buf).split(QLatin1Char('\n'), Qt::SkipEmptyParts), false);
            c->deleteLater();
          });
        }
      });
    }
  }
  if (reuse) {
    (new FileManagerService(&w))->start(); // owned by the window
  }

  return app.exec();
}