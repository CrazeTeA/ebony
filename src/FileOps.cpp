#include "FileOps.hpp"
#include <QDir>
#include <QFile>
#include <QFileInfo>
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
} // namespace mango::fileops