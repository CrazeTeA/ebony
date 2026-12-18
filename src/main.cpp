#include "FileChooserBackend.hpp"
#include "FileManagerService.hpp"
#include "FileSystemPane.hpp"
#include "ImageConvert.hpp"
#include "MainWindow.hpp"
#include "Theme.hpp"
#include <QApplication>
#include <QCommandLineParser>
#include <QDebug>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QGuiApplication>
#include <QLocalServer>
#include <QLocalSocket>
#include <QMenu>
#include <QStandardPaths>
#include <QStyleFactory>
#include <QTimer>
#include <QUrl>
#include <cstring>
#include <memory>
#include <unistd.h>
#include <QSettings>
#include "Language.hpp"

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

// Milliseconds since the process was started (dynamic linking and static init of libraries included).
qint64 processAgeMs() {
  QFile stat(QStringLiteral("/proc/self/stat"));
  QFile up(QStringLiteral("/proc/uptime"));
  if (!stat.open(QIODevice::ReadOnly) || !up.open(QIODevice::ReadOnly)) {
    return -1;
  }
  const QByteArray s = stat.readAll();
  const QList<QByteArray> f = s.mid(s.lastIndexOf(')') + 2).split(' ');
  if (f.size() < 20) {
    return -1;
  }
  const double start = f[19].toDouble() / static_cast<double>(sysconf(_SC_CLK_TCK));
  const double now = up.readAll().split(' ').value(0).toDouble();
  return static_cast<qint64>((now - start) * 1000.0);
}
} // namespace

int main(int argc, char *argv[]) {
  // The image converter of the operation queue is this same program: no window, no widgets, only the image plugins.
  if (argc >= 2 && std::strcmp(argv[1], "--convert-images") == 0) {
    return mango::imageconv::runCli(argc, argv);
  }
  const qint64 age0 = processAgeMs(); // before Qt starts: what the loader and the libraries cost
  QApplication app(argc, argv);

  const bool trace = qEnvironmentVariableIsSet("EBONY_TRACE_STARTUP");
  QElapsedTimer clock;
  clock.start();
  const auto mark = [&](const char *what) {
    if (trace) {
      qInfo("startup: %6lld ms  %s", static_cast<long long>(clock.elapsed()), what);
    }
  };
  if (trace) {
    qInfo("startup: process age when main() began: %lld ms", static_cast<long long>(age0));
  }

  app.setOrganizationName(QStringLiteral("ebony")); // QSettings -> ~/.config/ebony/ebony.conf
  app.setApplicationName(QStringLiteral("ebony"));
  app.setApplicationDisplayName(QStringLiteral("Ebony")); // window title
  app.setApplicationVersion(QStringLiteral(EBONY_VERSION)); // version from CMake
  QGuiApplication::setDesktopFileName(QStringLiteral("ebony")); // app_id on Wayland
  mango::i18n::install(QSettings().value(QStringLiteral("ui/language"), QStringLiteral("auto")).toString());

  QCommandLineParser parser;
  parser.setApplicationDescription(QStringLiteral("Ebony: keyboard-first file manager"));
  parser.addHelpOption();
  parser.addVersionOption(); // ebony --version
  parser.addPositionalArgument(
      QStringLiteral("path"),
      QStringLiteral("Folder to open (or a file to show in its folder). Several paths open in tabs."),
      QStringLiteral("[path...]"));
  const QCommandLineOption newInstance({QStringLiteral("n"), QStringLiteral("new-instance")},
                                       QStringLiteral("Do not reuse a running Ebony; open a separate window."));
  parser.addOption(newInstance);
  const QCommandLineOption portalBackend(QStringLiteral("portal-backend"),
                                         QStringLiteral("Started by the desktop portal: no window, only the file chooser."));
  parser.addOption(portalBackend);
  parser.process(app);
  mark("args parsed");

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
  const bool reuse = !parser.isSet(newInstance) && QSettings().value(QStringLiteral("startup/reuse"), true).toBool();
  const bool portalOnly = parser.isSet(portalBackend);
  if (reuse && !portalOnly) {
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
  mark("no running instance");

  app.setStyle(QStyleFactory::create(QStringLiteral("Fusion")));

  // Themes: load ~/.config/ebony/themes, apply the saved one, application palette.
  mango::theme::ThemeManager::instance().init();
  mark("theme");

  MainWindow w;
  mark("MainWindow built");
  if (!portalOnly) { // started by the portal: the window stays hidden until someone opens Ebony
    w.show();
  }
  mark("shown");
  if (!paths.isEmpty()) {
    w.openPaths(paths, true); // the first path replaces the start folder
  }
  QTimer::singleShot(0, &w, [mark] { mark("event loop running"); });
  // "Convert image..." at the end of the context menu of the file list, after the items of the plugins.
  QTimer::singleShot(0, &w, [&w] {
    const auto previous = FileSystemPane::menuExtender;
    FileSystemPane::menuExtender = [&w, previous](QMenu &menu, const QStringList &paths, const QString &dir) {
      if (previous) {
        previous(menu, paths, dir);
      }
      const QStringList images = mango::imageconv::images(paths);
      if (images.isEmpty() || mango::imageconv::formats().isEmpty()) {
        return;
      }
      menu.addAction(images.size() == 1 ? QObject::tr("Convert image…") : QObject::tr("Convert %1 images…").arg(images.size()),
                     [&w, images] { w.convertImages(images); });
    };
  });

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
  FileChooserBackend *chooser = nullptr;
  if (reuse) {
    // After the first frame: registration on the bus is a synchronous round trip.
    QTimer::singleShot(0, &w, [&w, &chooser] {
      (new FileManagerService(&w))->start(); // owned by the window
      chooser = new FileChooserBackend(&w);   // the file chooser of the desktop portal
      chooser->start();
    });
  }
  if (portalOnly) {
    // Without a window the process lives only while a chooser is open; it leaves a minute after the last one.
    app.setQuitOnLastWindowClosed(false);
    auto *idle = new QTimer(&w);
    idle->setInterval(60 * 1000);
    QObject::connect(idle, &QTimer::timeout, &w, [&w, &chooser, &app] {
      if (!w.isVisible() && (chooser == nullptr || !chooser->busy())) {
        app.quit();
      }
    });
    idle->start();
  }

  return app.exec();
}