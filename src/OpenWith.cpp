#include "OpenWith.hpp"
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QLocale>
#include <QMimeDatabase>
#include <QProcess>
#include <QSet>
#include <QStandardPaths>
#include <QUrl>

namespace mango::apps {
namespace {
using KeyFile = QHash<QString, QHash<QString, QString>>; // section -> key -> value

KeyFile parseKeyFile(const QString &path) {
  KeyFile kf;
  QFile f(path);
  if (!f.open(QIODevice::ReadOnly | QIODevice::Text)) {
    return kf;
  }
  QString section;
  while (!f.atEnd()) {
    const QString line = QString::fromUtf8(f.readLine()).trimmed();
    if (line.isEmpty() || line.startsWith(QLatin1Char('#'))) {
      continue;
    }
    if (line.startsWith(QLatin1Char('[')) && line.endsWith(QLatin1Char(']'))) {
      section = line.mid(1, line.size() - 2);
      continue;
    }
    const qsizetype eq = line.indexOf(QLatin1Char('='));
    if (eq > 0) {
      kf[section].insert(line.left(eq).trimmed(), line.mid(eq + 1).trimmed());
    }
  }
  return kf;
}

struct Index {
  QHash<QString, QStringList> defaults; // mime -> desktop ids (mimeapps.list; the user's config comes first)
  QHash<QString, QStringList> added;
  QHash<QString, QStringList> removed;
  QHash<QString, QStringList> cache; // mimeinfo.cache of the applications folders
  QHash<QString, App> apps;          // id -> parsed desktop file (empty id = not usable)
  QElapsedTimer age;
};

void mergeList(QHash<QString, QStringList> &dst, const QHash<QString, QString> &src) {
  for (auto it = src.cbegin(); it != src.cend(); ++it) {
    dst[it.key()] += it.value().split(QLatin1Char(';'), Qt::SkipEmptyParts);
  }
}

void mergeMimeApps(Index &idx, const QString &path) {
  const KeyFile kf = parseKeyFile(path);
  mergeList(idx.defaults, kf.value(QStringLiteral("Default Applications")));
  mergeList(idx.added, kf.value(QStringLiteral("Added Associations")));
  mergeList(idx.removed, kf.value(QStringLiteral("Removed Associations")));
}

void rebuild(Index &idx) {
  idx.defaults.clear();
  idx.added.clear();
  idx.removed.clear();
  idx.cache.clear();
  idx.apps.clear();
  const QStringList cfgDirs = QStandardPaths::standardLocations(QStandardPaths::GenericConfigLocation);
  for (const QString &d : cfgDirs) { // the user's ~/.config first, then /etc/xdg
    mergeMimeApps(idx, d + QStringLiteral("/mimeapps.list"));
  }
  const QStringList appDirs = QStandardPaths::standardLocations(QStandardPaths::ApplicationsLocation);
  for (const QString &d : appDirs) {
    mergeMimeApps(idx, d + QStringLiteral("/mimeapps.list"));
    mergeList(idx.cache, parseKeyFile(d + QStringLiteral("/mimeinfo.cache")).value(QStringLiteral("MIME Cache")));
  }
  idx.age.start();
}

// Rebuilt at most once a minute: installing a program shows up soon, a menu never waits for a rescan.
Index &index() {
  static Index idx;
  if (!idx.age.isValid() || idx.age.elapsed() > 60000) {
    rebuild(idx);
  }
  return idx;
}

const App &loadApp(Index &idx, const QString &id) {
  const auto cached = idx.apps.constFind(id);
  if (cached != idx.apps.constEnd()) {
    return cached.value();
  }
  App app;
  const QStringList appDirs = QStandardPaths::standardLocations(QStandardPaths::ApplicationsLocation);
  for (const QString &d : appDirs) {
    const QString file = d + QLatin1Char('/') + id;
    if (!QFileInfo::exists(file)) {
      continue;
    }
    const QHash<QString, QString> e = parseKeyFile(file).value(QStringLiteral("Desktop Entry"));
    const bool usable = e.value(QStringLiteral("Type")) == QLatin1String("Application") &&
                        e.value(QStringLiteral("NoDisplay")) != QLatin1String("true") &&
                        e.value(QStringLiteral("Hidden")) != QLatin1String("true") &&
                        e.value(QStringLiteral("Terminal")) != QLatin1String("true") && // no terminal here
                        !e.value(QStringLiteral("Exec")).isEmpty();
    const QString tryExec = e.value(QStringLiteral("TryExec"));
    const bool present = tryExec.isEmpty() || !QStandardPaths::findExecutable(tryExec).isEmpty() ||
                         QFileInfo::exists(tryExec);
    if (usable && present) {
      const QString lang = QLocale().name(); // "uk_UA"
      const QStringList nameKeys{QStringLiteral("Name[") + lang + QLatin1Char(']'),
                                 QStringLiteral("Name[") + lang.section(QLatin1Char('_'), 0, 0) + QLatin1Char(']'),
                                 QStringLiteral("Name")};
      for (const QString &k : nameKeys) {
        if (e.contains(k)) {
          app.name = e.value(k);
          break;
        }
      }
      app.id = id;
      app.exec = e.value(QStringLiteral("Exec"));
      app.icon = e.value(QStringLiteral("Icon"));
      const QStringList cats = e.value(QStringLiteral("Categories")).split(QLatin1Char(';'), Qt::SkipEmptyParts);
      app.archiver = cats.contains(QStringLiteral("Archiving")) || cats.contains(QStringLiteral("Compression"));
    }
    break; // the first file found wins (the user's folder comes first)
  }
  return idx.apps.insert(id, app).value();
}

// Expands the field codes of one Exec argument. %F and %U (whole arguments) are handled by the caller.
QString expandArg(const QString &a, const App &app, const QString &file) {
  QString out;
  for (qsizetype i = 0; i < a.size(); ++i) {
    if (a[i] != QLatin1Char('%') || i + 1 >= a.size()) {
      out += a[i];
      continue;
    }
    const QChar c = a[++i];
    if (c == QLatin1Char('f')) {
      out += file;
    } else if (c == QLatin1Char('u')) {
      out += QUrl::fromLocalFile(file).toString(QUrl::FullyEncoded);
    } else if (c == QLatin1Char('c')) {
      out += app.name;
    } else if (c == QLatin1Char('%')) {
      out += QLatin1Char('%');
    } // %i %k %d %n ... are dropped
  }
  return out;
}
} // namespace

QList<App> appsForMime(const QString &mime) {
  Index &idx = index();
  QStringList mimes{mime};
  const QMimeType mt = QMimeDatabase().mimeTypeForName(mime);
  if (mt.isValid()) { // the exact type first, then its aliases and parents ("text/x-c++src" -> "text/plain")
    mimes = QStringList{mt.name()};
    mimes += mt.aliases();
    mimes += mt.allAncestors();
  }
  QSet<QString> removed;
  QStringList ids;
  for (const QString &m : mimes) {
    for (const QString &id : idx.removed.value(m)) {
      removed.insert(id);
    }
    ids += idx.defaults.value(m);
    ids += idx.added.value(m);
    ids += idx.cache.value(m);
  }
  QList<App> out;
  QSet<QString> seen;
  for (const QString &id : ids) {
    if (seen.contains(id) || removed.contains(id)) {
      continue;
    }
    seen.insert(id);
    const App &app = loadApp(idx, id);
    if (!app.id.isEmpty()) {
      out.push_back(app);
    }
  }
  return out;
}

App defaultFor(const QString &mime) {
  Index &idx = index();
  QStringList mimes{mime};
  const QMimeType mt = QMimeDatabase().mimeTypeForName(mime);
  if (mt.isValid()) {
    mimes = QStringList{mt.name()};
    mimes += mt.aliases();
    mimes += mt.allAncestors();
  }
  QSet<QString> removed;
  for (const QString &m : mimes) {
    for (const QString &id : idx.removed.value(m)) {
      removed.insert(id);
    }
  }
  for (const QString &m : mimes) {
    for (const QString &id : idx.defaults.value(m)) {
      if (removed.contains(id)) {
        continue;
      }
      const App &app = loadApp(idx, id);
      if (!app.id.isEmpty()) {
        return app;
      }
    }
  }
  return App{};
}

bool setDefault(const QString &mime, const QString &appId) {
  const bool ok = QProcess::execute(QStringLiteral("xdg-mime"), {QStringLiteral("default"), appId, mime}) == 0;
  index().age.invalidate(); // the next lookup reads mimeapps.list again
  return ok;
}

bool launch(const App &app, const QStringList &paths) {
  QStringList parts = QProcess::splitCommand(app.exec);
  if (parts.isEmpty() || paths.isEmpty()) {
    return false;
  }
  const QString exe = parts.takeFirst();
  const bool takesMany = parts.contains(QStringLiteral("%F")) || parts.contains(QStringLiteral("%U"));

  const auto run = [&](const QStringList &files) {
    QStringList args;
    for (const QString &a : parts) {
      if (a == QLatin1String("%F")) {
        args += files;
      } else if (a == QLatin1String("%U")) {
        for (const QString &f : files) {
          args << QUrl::fromLocalFile(f).toString(QUrl::FullyEncoded);
        }
      } else {
        const QString s = expandArg(a, app, files.value(0));
        if (!s.isEmpty() || !a.startsWith(QLatin1Char('%'))) {
          args << s; // an argument that was only an unsupported field code disappears
        }
      }
    }
    return QProcess::startDetached(exe, args, QFileInfo(files.value(0)).absolutePath());
  };

  if (takesMany) {
    return run(paths);
  }
  bool ok = true;
  for (const QString &p : paths) { // %f / %u: one process per file
    ok = run(QStringList{p}) && ok;
  }
  return ok;
}
} // namespace mango::apps