#include "Archive.hpp"
#include <QCryptographicHash>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QProcess>
#include <QStandardPaths>
#include <algorithm>

namespace mango::archive {
namespace {
// Longest first, so that ".tar.gz" wins over ".gz".
const QStringList &extensions() {
  static const QStringList l{
      QStringLiteral(".tar.gz"), QStringLiteral(".tar.xz"), QStringLiteral(".tar.bz2"), QStringLiteral(".tar.zst"),
      QStringLiteral(".tgz"),    QStringLiteral(".txz"),    QStringLiteral(".tbz2"),    QStringLiteral(".tbz"),
      QStringLiteral(".tzst"),   QStringLiteral(".tar"),    QStringLiteral(".zip"),     QStringLiteral(".jar"),
      QStringLiteral(".7z"),     QStringLiteral(".rar"),    QStringLiteral(".iso"),     QStringLiteral(".cpio"),
      QStringLiteral(".gz"),     QStringLiteral(".xz"),     QStringLiteral(".bz2"),     QStringLiteral(".zst")};
  return l;
}

QString matchExt(const QString &name) {
  const QString lower = name.toLower();
  for (const QString &e : extensions()) {
    if (lower.endsWith(e) && lower.size() > e.size()) {
      return e;
    }
  }
  return {};
}

bool hasExe(const char *name) { return !QStandardPaths::findExecutable(QString::fromLatin1(name)).isEmpty(); }
QString sevenZip() { return hasExe("7z") ? QStringLiteral("7z") : QStringLiteral("7za"); }

// "docs.zip" exists -> "docs_2.zip", "docs_3.zip", ...
QString uniqueName(const QString &dir, const QString &stem, const QString &ext) {
  QString p = dir + QLatin1Char('/') + stem + ext;
  for (int n = 2; QFileInfo::exists(p); ++n) {
    p = dir + QLatin1Char('/') + stem + QLatin1Char('_') + QString::number(n) + ext;
  }
  return p;
}

QString cacheRoot() {
  return QStandardPaths::writableLocation(QStandardPaths::GenericCacheLocation) + QStringLiteral("/ebony/archives");
}

// The most useful line of the tool output: the first one that mentions an error, else the last non-empty one.
QString errorLine(const QString &output) {
  const QStringList lines = output.split(QLatin1Char('\n'), Qt::SkipEmptyParts);
  for (auto it = lines.crbegin(); it != lines.crend(); ++it) {
    if (it->contains(QLatin1String("rror"), Qt::CaseInsensitive)) {
      return it->trimmed();
    }
  }
  return lines.isEmpty() ? QString() : lines.last().trimmed();
}

enum class Kind { Rar, SevenZ, Bare, Tar };
Kind kindOf(const QString &name) {
  const QString e = matchExt(name);
  if (e == QLatin1String(".rar")) {
    return Kind::Rar;
  }
  if (e == QLatin1String(".7z")) {
    return Kind::SevenZ;
  }
  if (e == QLatin1String(".gz") || e == QLatin1String(".xz") || e == QLatin1String(".bz2") ||
      e == QLatin1String(".zst")) {
    return Kind::Bare; // a single compressed file, not a tar
  }
  return Kind::Tar; // zip, tar.*, iso, cpio: libarchive (bsdtar) reads them all
}
} // namespace

bool isArchive(const QString &path) {
  const QFileInfo fi(path);
  return fi.isFile() && !matchExt(fi.fileName()).isEmpty();
}

QString baseName(const QString &fileName) {
  const QString e = matchExt(fileName);
  return e.isEmpty() ? QFileInfo(fileName).completeBaseName() : fileName.left(fileName.size() - e.size());
}

QString defaultStem(const QStringList &paths) {
  if (paths.size() == 1) {
    const QFileInfo fi(paths.first());
    return fi.isDir() ? fi.fileName() : fi.completeBaseName();
  }
  const QString parent = QFileInfo(paths.value(0)).absoluteDir().dirName();
  return parent.isEmpty() ? QStringLiteral("Archive") : parent;
}

const QList<Format> &formats() {
  static const QList<Format> list = [] {
    QList<Format> l;
    if (hasExe("zip")) {
      l.push_back({QStringLiteral("zip"), QStringLiteral("ZIP"), QStringLiteral(".zip"), 0, 9, 6});
    }
    if (hasExe("7z") || hasExe("7za")) {
      l.push_back({QStringLiteral("7z"), QStringLiteral("7z"), QStringLiteral(".7z"), 0, 9, 5});
    }
    if (hasExe("tar")) {
      if (hasExe("gzip")) {
        l.push_back({QStringLiteral("tar.gz"), QStringLiteral("tar.gz"), QStringLiteral(".tar.gz"), 1, 9, 6});
      }
      if (hasExe("xz")) {
        l.push_back({QStringLiteral("tar.xz"), QStringLiteral("tar.xz"), QStringLiteral(".tar.xz"), 0, 9, 6});
      }
      if (hasExe("zstd")) {
        l.push_back({QStringLiteral("tar.zst"), QStringLiteral("tar.zst"), QStringLiteral(".tar.zst"), 1, 19, 3});
      }
      if (hasExe("bzip2")) {
        l.push_back({QStringLiteral("tar.bz2"), QStringLiteral("tar.bz2"), QStringLiteral(".tar.bz2"), 1, 9, 9});
      }
      l.push_back({QStringLiteral("tar"), QStringLiteral("tar"), QStringLiteral(".tar"), 0, 0, 0});
    }
    return l;
  }();
  return list;
}

const Format *formatById(const QString &id) {
  for (const Format &f : formats()) {
    if (f.id == id) {
      return &f;
    }
  }
  return nullptr;
}

QString sourceOf(const QString &dir) {
  const QString root = cacheRoot() + QLatin1Char('/');
  if (!dir.startsWith(root)) {
    return {};
  }
  const QStringList parts = dir.mid(root.size()).split(QLatin1Char('/'), Qt::SkipEmptyParts);
  if (parts.size() != 2) { // <key>/<archive name>: the root of an opened archive
    return {};
  }
  QFile f(root + parts.first() + QStringLiteral("/.source"));
  if (!f.open(QIODevice::ReadOnly)) {
    return {};
  }
  const QString src = QString::fromUtf8(f.readAll());
  return QFileInfo::exists(src) ? src : QString();
}
} // namespace mango::archive

using namespace mango::archive;

ArchiveManager::ArchiveManager(QObject *parent) : QObject(parent) {}

void ArchiveManager::enqueue(Job job) {
  queue_.enqueue(std::move(job));
  startNext();
}

void ArchiveManager::finishJob(const Job &job, bool ok, const QString &err) {
  if (job.finish) {
    job.finish(ok);
  }
  if (!ok || !job.silent) {
    emit done(ok ? job.okText : job.failText + (err.isEmpty() ? QString() : QStringLiteral(": ") + err), ok);
  }
  running_ = false;
  startNext();
}

void ArchiveManager::startNext() {
  if (running_ || queue_.isEmpty()) {
    return;
  }
  running_ = true;
  const Job job = queue_.dequeue();
  emit busy(job.title);
  if (QStandardPaths::findExecutable(job.program).isEmpty()) {
    finishJob(job, false, tr("%1 is not installed").arg(job.program));
    return;
  }
  if (job.prepare && !job.prepare()) {
    finishJob(job, false, tr("cannot create the folder"));
    return;
  }
  auto *p = new QProcess(this);
  p->setProgram(job.program);
  p->setArguments(job.args);
  if (!job.workDir.isEmpty()) {
    p->setWorkingDirectory(job.workDir);
  }
  p->setStandardInputFile(QProcess::nullDevice()); // a password prompt must fail, not hang
  if (job.stdoutFile.isEmpty()) {
    p->setProcessChannelMode(QProcess::MergedChannels);
  } else {
    p->setStandardOutputFile(job.stdoutFile);
  }
  connect(p, &QProcess::errorOccurred, this, [this, p, job](QProcess::ProcessError e) {
    if (e == QProcess::FailedToStart) {
      const QString msg = p->errorString();
      p->deleteLater();
      finishJob(job, false, msg);
    }
  });
  connect(p, &QProcess::finished, this, [this, p, job](int code, QProcess::ExitStatus st) {
    const bool ok = st == QProcess::NormalExit && code <= job.maxOkCode;
    const QString err = ok ? QString() : errorLine(QString::fromUtf8(p->readAll()));
    p->deleteLater();
    finishJob(job, ok, err);
  });
  p->start();
}

ArchiveManager::Job ArchiveManager::extractJob(const QString &archive, const QString &target) const {
  const QString name = QFileInfo(archive).fileName();
  Job j;
  j.title = tr("Extracting %1…").arg(name);
  j.okText = tr("Extracted %1").arg(name);
  j.failText = tr("Could not extract %1").arg(name);
  j.prepare = [target] { return QDir().mkpath(target); };
  switch (kindOf(name)) {
  case Kind::Rar:
    j.program = QStringLiteral("unrar");
    j.args = QStringList{QStringLiteral("x"), QStringLiteral("-y"), QStringLiteral("-o-"), QStringLiteral("-idq"),
                         archive, target + QLatin1Char('/')};
    j.maxOkCode = 1;
    break;
  case Kind::SevenZ:
    j.program = sevenZip();
    j.args = QStringList{QStringLiteral("x"), QStringLiteral("-y"), QStringLiteral("-bd"), QStringLiteral("-aos"),
                         QStringLiteral("-o") + target, archive};
    j.maxOkCode = 1;
    break;
  case Kind::Bare: {
    const QString e = matchExt(name);
    const QString out = uniqueName(target, name.left(name.size() - e.size()), QString());
    j.program = e == QLatin1String(".gz")    ? QStringLiteral("gzip")
                : e == QLatin1String(".xz")  ? QStringLiteral("xz")
                : e == QLatin1String(".bz2") ? QStringLiteral("bzip2")
                                             : QStringLiteral("zstd");
    j.args = QStringList{QStringLiteral("-dc"), archive};
    j.stdoutFile = out;
    j.finish = [out](bool ok) {
      if (!ok) {
        QFile::remove(out);
      }
    };
    break;
  }
  case Kind::Tar:
    j.program = QStringLiteral("bsdtar");
    j.args = QStringList{QStringLiteral("-xf"), archive, QStringLiteral("-C"), target,
                         QStringLiteral("-k")}; // -k: keep existing files
    break;
  }
  return j;
}

void ArchiveManager::extract(const QStringList &archives, const QString &destDir, bool intoNewFolder) {
  for (const QString &a : archives) {
    const QString target =
        intoNewFolder ? uniqueName(destDir, baseName(QFileInfo(a).fileName()), QString()) : destDir;
    enqueue(extractJob(a, target));
  }
}

void ArchiveManager::browse(const QString &archive, qulonglong tag) {
  if (!pruned_) { // temporary copies older than 3 days are removed
    pruned_ = true;
    const QDateTime limit = QDateTime::currentDateTime().addDays(-3);
    const QFileInfoList old = QDir(cacheRoot()).entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot);
    for (const QFileInfo &d : old) {
      const QFileInfo marker(d.absoluteFilePath() + QStringLiteral("/.complete"));
      if ((marker.exists() ? marker.lastModified() : d.lastModified()) < limit) {
        QDir(d.absoluteFilePath()).removeRecursively();
      }
    }
  }
  const QFileInfo fi(archive);
  const QByteArray id = (archive + QLatin1Char('|') + QString::number(fi.size()) + QLatin1Char('|') +
                         QString::number(fi.lastModified().toSecsSinceEpoch()))
                            .toUtf8();
  const QString key = QString::fromLatin1(QCryptographicHash::hash(id, QCryptographicHash::Sha1).toHex().left(12));
  const QString root = cacheRoot() + QLatin1Char('/') + key;
  const QString dir = root + QLatin1Char('/') + fi.fileName(); // the tab shows the archive name
  const QString marker = root + QStringLiteral("/.complete");
  if (QFileInfo::exists(marker)) { // extracted before: open at once
    QFile(marker).setFileTime(QDateTime::currentDateTime(), QFileDevice::FileModificationTime);
    emit browseReady(dir, tag);
    return;
  }
  Job j = extractJob(archive, dir);
  j.silent = true;
  const auto inner = j.finish;
  j.finish = [this, inner, marker, root, archive, dir, tag](bool ok) {
    if (inner) {
      inner(ok);
    }
    if (ok) {
      QFile src(root + QStringLiteral("/.source")); // goUp() at the root of the archive returns to its folder
      if (src.open(QIODevice::WriteOnly)) {
        src.write(archive.toUtf8());
        src.close();
      }
      QFile f(marker);
      if (f.open(QIODevice::WriteOnly)) {
        f.close();
      }
      emit browseReady(dir, tag);
    } else {
      QDir(dir).removeRecursively();
    }
  };
  enqueue(std::move(j));
}

void ArchiveManager::compress(const QStringList &paths, const QString &outDir, const QString &stem,
                              const QString &formatId, int level) {
  const Format *f = formatById(formatId);
  if (f == nullptr || paths.isEmpty()) {
    emit done(tr("This archive format is not available"), false);
    return;
  }
  level = std::clamp(level, f->minLevel, f->maxLevel);
  QStringList names; // relative to the folder of the items; "./" protects names that start with "-"
  for (const QString &p : paths) {
    const QString n = QFileInfo(p).fileName();
    names << (n.startsWith(QLatin1Char('-')) ? QStringLiteral("./") + n : n);
  }
  const QString finalPath = uniqueName(outDir, stem, f->ext);
  const QString fn = QFileInfo(finalPath).fileName();
  // The temporary name keeps the real extension (zip appends ".zip" to names without it).
  const QString tmp =
      outDir + QStringLiteral("/.") + fn.left(fn.size() - f->ext.size()) + QStringLiteral(".part") + f->ext;
  const QString n = QString::number(level);

  Job j;
  j.title = tr("Compressing to %1…").arg(fn);
  j.okText = tr("Created %1").arg(fn);
  j.failText = tr("Could not create %1").arg(fn);
  j.workDir = QFileInfo(paths.first()).absolutePath();
  if (f->id == QLatin1String("zip")) {
    j.program = QStringLiteral("zip");
    j.args = QStringList{QStringLiteral("-r"), QStringLiteral("-q"), QStringLiteral("-y"), QLatin1Char('-') + n, tmp};
  } else if (f->id == QLatin1String("7z")) {
    j.program = sevenZip();
    j.args = QStringList{QStringLiteral("a"), QStringLiteral("-bd"), QStringLiteral("-y"),
                         QStringLiteral("-mx=") + n, tmp};
    j.maxOkCode = 1;
  } else {
    j.program = QStringLiteral("tar");
    QString cmd;
    if (f->id == QLatin1String("tar.gz")) {
      cmd = QStringLiteral("gzip -") + n;
    } else if (f->id == QLatin1String("tar.xz")) {
      cmd = QStringLiteral("xz -") + n + QStringLiteral(" -T0");
    } else if (f->id == QLatin1String("tar.bz2")) {
      cmd = QStringLiteral("bzip2 -") + n;
    } else if (f->id == QLatin1String("tar.zst")) {
      cmd = QStringLiteral("zstd -") + n + QStringLiteral(" -T0");
    }
    if (!cmd.isEmpty()) {
      j.args << QStringLiteral("-I") << cmd;
    }
    j.args << QStringLiteral("-cf") << tmp;
  }
  j.args += names;
  j.finish = [tmp, finalPath](bool ok) {
    if (!ok || !QFile::rename(tmp, finalPath)) {
      QFile::remove(tmp);
    }
  };
  enqueue(std::move(j));
}