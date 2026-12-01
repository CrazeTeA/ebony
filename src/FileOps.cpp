#include "FileOps.hpp"
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QSaveFile>
#include <QStandardPaths>
#include <QUrl>
#include <filesystem>
#include <string>
#include <system_error>

namespace mango::fileops {
namespace fs = std::filesystem;

namespace {
// Пути в байтах локальной кодировки: безопасно для имён не в UTF-8.
fs::path toPath(const QString &p) {
  const QByteArray b = QFile::encodeName(p);
  return fs::path(std::string(b.constData(), static_cast<std::size_t>(b.size())));
}

bool taken(const QString &path) {
  const QFileInfo fi(path);
  return fi.exists() || fi.isSymLink(); // битая ссылка тоже занимает имя
}

void addError(OpResult &r, const QString &name, const std::error_code &ec) {
  ++r.failed;
  if (r.firstError.isEmpty()) {
    r.firstError = QStringLiteral("%1: %2").arg(name, QString::fromStdString(ec.message()));
  }
}
} // namespace

QString uniqueName(const QString &dir, const QString &name) {
  const QDir d(dir);
  if (!taken(d.filePath(name))) {
    return name;
  }
  QString base = name;
  QString ext;
  const int dot = name.lastIndexOf(QLatin1Char('.'));
  if (dot > 0) {
    base = name.left(dot);
    ext = name.mid(dot);
    if (base.endsWith(QLatin1String(".tar"))) { // архивы вида x.tar.gz
      ext = base.mid(base.size() - 4) + ext;
      base.chop(4);
    }
  }
  for (int n = 1;; ++n) {
    const QString suffix = n == 1 ? QStringLiteral("_copy") : QStringLiteral("_copy%1").arg(n);
    const QString candidate = base + suffix + ext;
    if (!taken(d.filePath(candidate))) {
      return candidate;
    }
  }
}

OpResult copyOrMove(const QStringList &sources, const QString &dstDir, bool move) {
  OpResult r;
  const QString canonDst = QFileInfo(dstDir).canonicalFilePath();
  for (const QString &src : sources) {
    const QFileInfo sfi(src);
    const QString name = sfi.fileName();
    if (move && QFileInfo(sfi.absolutePath()).canonicalFilePath() == canonDst) {
      continue; // перенос в ту же папку ничего не меняет
    }
    if (sfi.isDir() && !sfi.isSymLink()) {
      const QString canonSrc = sfi.canonicalFilePath();
      const QString prefix = canonSrc + QLatin1Char('/');
      if (canonDst == canonSrc || canonDst.startsWith(prefix)) {
        ++r.failed;
        if (r.firstError.isEmpty()) {
          r.firstError = QStringLiteral("cannot place folder \"%1\" inside itself").arg(name);
        }
        continue;
      }
    }
    const QString target = QDir(dstDir).filePath(uniqueName(dstDir, name));
    std::error_code ec;
    if (move) {
      fs::rename(toPath(src), toPath(target), ec);
      if (ec == std::errc::cross_device_link) { // другой раздел: копия + удаление
        ec.clear();
        fs::copy(toPath(src), toPath(target), fs::copy_options::recursive | fs::copy_options::copy_symlinks, ec);
        if (!ec) {
          fs::remove_all(toPath(src), ec);
        }
      }
    } else {
      fs::copy(toPath(src), toPath(target), fs::copy_options::recursive | fs::copy_options::copy_symlinks, ec);
    }
    if (ec) {
      addError(r, name, ec);
    } else {
      ++r.ok;
    }
  }
  return r;
}

OpResult moveToTrash(const QStringList &paths) {
  OpResult r;
  for (const QString &p : paths) {
    if (QFile::moveToTrash(p)) {
      ++r.ok;
    } else {
      ++r.failed;
      if (r.firstError.isEmpty()) {
        r.firstError = QStringLiteral("could not move \"%1\" to the trash").arg(QFileInfo(p).fileName());
      }
    }
  }
  return r;
}

OpResult removePermanently(const QStringList &paths) {
  OpResult r;
  for (const QString &p : paths) {
    std::error_code ec;
    fs::remove_all(toPath(p), ec); // симлинки удаляются сами, без перехода по ним
    if (ec) {
      addError(r, QFileInfo(p).fileName(), ec);
    } else {
      ++r.ok;
    }
  }
  return r;
}
// ---------- The trash ----------

QString trashDir() {
  return QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation) + QStringLiteral("/Trash");
}

bool isTrashRoot(const QString &path) {
  return QDir::cleanPath(path) == QDir::cleanPath(trashDir() + QStringLiteral("/files"));
}

namespace {
QString infoOf(const QString &name) {
  return trashDir() + QStringLiteral("/info/") + name + QStringLiteral(".trashinfo");
}

// Only direct children of $trash/files are ever touched: this keeps "delete" away from every other place.
bool inTrashFiles(const QString &path) {
  const QFileInfo fi(path);
  return !fi.fileName().isEmpty() &&
         QDir::cleanPath(fi.absolutePath()) == QDir::cleanPath(trashDir() + QStringLiteral("/files"));
}

// "Path=" of the .trashinfo: percent-encoded; absolute, or relative to the folder that holds Trash.
QString originalPath(const QString &name) {
  QFile f(infoOf(name));
  if (!f.open(QIODevice::ReadOnly | QIODevice::Text)) {
    return {};
  }
  const QStringList lines = QString::fromUtf8(f.read(65536)).split(QLatin1Char('\n'));
  for (const QString &raw : lines) {
    const QString l = raw.trimmed();
    if (!l.startsWith(QLatin1String("Path="))) {
      continue;
    }
    const QString p = QUrl::fromPercentEncoding(l.mid(5).toUtf8());
    if (p.isEmpty()) {
      return {};
    }
    if (QDir::isAbsolutePath(p)) {
      return QDir::cleanPath(p);
    }
    if (p.split(QLatin1Char('/')).contains(QStringLiteral(".."))) {
      return {};
    }
    return QDir::cleanPath(QFileInfo(trashDir()).absolutePath() + QLatin1Char('/') + p);
  }
  return {};
}

// The cache of directory sizes: drop the line of a directory that has left the trash.
void forgetDirSize(const QString &name) {
  const QString path = trashDir() + QStringLiteral("/directorysizes");
  QFile in(path);
  if (!in.open(QIODevice::ReadOnly | QIODevice::Text)) {
    return;
  }
  const QStringList lines = QString::fromUtf8(in.readAll()).split(QLatin1Char('\n'), Qt::SkipEmptyParts);
  in.close();
  QStringList keep;
  for (const QString &l : lines) {
    const QStringList parts = l.split(QLatin1Char(' '), Qt::SkipEmptyParts); // size mtime encoded-name
    if (parts.size() >= 3 && QUrl::fromPercentEncoding(parts.mid(2).join(QLatin1Char(' ')).toUtf8()) == name) {
      continue;
    }
    keep << l;
  }
  if (keep.size() == lines.size()) {
    return;
  }
  QString text = keep.join(QLatin1Char('\n'));
  if (!keep.isEmpty()) {
    text += QLatin1Char('\n');
  }
  QSaveFile out(path);
  if (out.open(QIODevice::WriteOnly | QIODevice::Text)) {
    out.write(text.toUtf8());
    out.commit();
  }
}

bool isRealDir(const QString &p) {
  const QFileInfo fi(p);
  return fi.isDir() && !fi.isSymLink();
}
} // namespace

// Puts the items back where they were deleted from (the .trashinfo says where). If the name is taken now,
// the item gets a free name next to it; a missing folder is created.
OpResult restoreFromTrash(const QStringList &paths) {
  OpResult r;
  for (const QString &p : paths) {
    const QString name = QFileInfo(p).fileName();
    const auto fail = [&r, &name](const QString &why) {
      ++r.failed;
      if (r.firstError.isEmpty()) {
        r.firstError = QStringLiteral("%1: %2").arg(name, why);
      }
    };
    if (!inTrashFiles(p)) {
      fail(QStringLiteral("not in the trash"));
      continue;
    }
    const QString orig = originalPath(name);
    if (orig.isEmpty()) {
      fail(QStringLiteral("the original location is unknown"));
      continue;
    }
    const QFileInfo ofi(orig);
    const QString destDir = ofi.absolutePath();
    if (!QDir().mkpath(destDir)) {
      fail(QStringLiteral("cannot create %1").arg(destDir));
      continue;
    }
    const bool wasDir = isRealDir(p);
    const QString target = QDir(destDir).filePath(uniqueName(destDir, ofi.fileName()));
    std::error_code ec;
    fs::rename(toPath(p), toPath(target), ec);
    if (ec == std::errc::cross_device_link) { // another partition: copy + delete
      ec.clear();
      fs::copy(toPath(p), toPath(target), fs::copy_options::recursive | fs::copy_options::copy_symlinks, ec);
      if (!ec) {
        fs::remove_all(toPath(p), ec);
      }
    }
    if (ec) {
      addError(r, name, ec);
      continue;
    }
    QFile::remove(infoOf(name));
    if (wasDir) {
      forgetDirSize(name);
    }
    ++r.ok;
  }
  return r;
}

// Deletes for good: the item and its .trashinfo record. Anything outside $trash/files is refused.
OpResult deleteFromTrash(const QStringList &paths) {
  OpResult r;
  for (const QString &p : paths) {
    const QString name = QFileInfo(p).fileName();
    if (!inTrashFiles(p)) {
      ++r.failed;
      if (r.firstError.isEmpty()) {
        r.firstError = QStringLiteral("%1: not in the trash").arg(name);
      }
      continue;
    }
    const bool wasDir = isRealDir(p);
    std::error_code ec;
    fs::remove_all(toPath(p), ec);
    if (ec) {
      addError(r, name, ec);
      continue;
    }
    QFile::remove(infoOf(name));
    if (wasDir) {
      forgetDirSize(name);
    }
    ++r.ok;
  }
  return r;
}

OpResult emptyTrash() {
  const QDir files(trashDir() + QStringLiteral("/files"));
  QStringList all;
  const QFileInfoList entries =
      files.entryInfoList(QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Hidden | QDir::System);
  for (const QFileInfo &fi : entries) {
    all << fi.absoluteFilePath();
  }
  const OpResult r = deleteFromTrash(all);
  // Records of items that are no longer there (left by other programs or by earlier versions).
  const QDir info(trashDir() + QStringLiteral("/info"));
  const QStringList records = info.entryList({QStringLiteral("*.trashinfo")}, QDir::Files | QDir::Hidden);
  for (const QString &rec : records) {
    const QString name = rec.left(rec.size() - QStringLiteral(".trashinfo").size());
    const QFileInfo item(files.filePath(name));
    if (!item.exists() && !item.isSymLink()) {
      QFile::remove(info.filePath(rec));
    }
  }
  if (r.failed == 0) {
    QFile::remove(trashDir() + QStringLiteral("/directorysizes"));
  }
  return r;
}
} // namespace mango::fileops