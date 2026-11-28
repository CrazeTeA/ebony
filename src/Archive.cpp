#include "Archive.hpp"
#include <QCryptographicHash>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QProcess>
#include <QProcessEnvironment>
#include <QRegularExpression>
#include <QStandardPaths>
#include <memory>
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

  bool splitVirtual(const QString &path, Split *out) {
  const QString clean = QDir::cleanPath(path);
  if (!clean.startsWith(QLatin1Char('/'))) {
    return false;
  }
  const QStringList parts = clean.split(QLatin1Char('/'), Qt::SkipEmptyParts);
  QString prefix;
  for (qsizetype i = 0; i < parts.size(); ++i) {
    prefix += QLatin1Char('/') + parts[i];
    const QFileInfo fi(prefix);
    if (!fi.exists()) {
      return false;
    }
    if (fi.isFile()) {
      if (matchExt(fi.fileName()).isEmpty()) {
        return false;
      }
      if (out != nullptr) {
        out->archive = prefix;
        out->inner = QStringList(parts.mid(i + 1)).join(QLatin1Char('/'));
      }
      return true;
    }
  }
  return false;
}
} // namespace mango::archive

using namespace mango::archive;

ArchiveManager::ArchiveManager(OperationQueue *queue, QObject *parent) : QObject(parent), queue_(queue) {}

OperationQueue::Command ArchiveManager::extractCommand(const Extraction &r, const QByteArray &password) const {
  const QString &archive = r.archive;
  const QString &target = r.target;
  const QString name = QFileInfo(archive).fileName();
  const bool pw = !password.isEmpty();
  OperationQueue::Command c;
  c.title = tr("Extracting %1").arg(name);
  c.okText = tr("Extracted %1").arg(name);
  c.failText = tr("Could not extract %1").arg(name);
  c.failName = name;
  c.askPassword = true;
  c.password = password;
  c.silent = r.silent;
  c.measure = QStringList{archive}; // the progress: how much of the archive has been read
  c.makeDir = target;
  if (r.fresh) {
    c.freshDir = target; // a folder made for this job goes away if the job fails or is cancelled
  }
  const QString e = matchExt(name);
  Kind kind = kindOf(name);
  // bsdtar cannot decrypt AES zips and its names can differ from the listing of 7z: use 7z for these
  const bool zipLike = e == QLatin1String(".zip") || e == QLatin1String(".jar") || e == QLatin1String(".iso");
  if (kind == Kind::Tar && zipLike && (pw || !r.only.isEmpty())) {
    kind = Kind::SevenZ;
  }
  switch (kind) {
  case Kind::Rar: {
    QStringList a{QStringLiteral("x"), QStringLiteral("-y"), QStringLiteral("-o-"),
                  pw ? QStringLiteral("-idp") : QStringLiteral("-idq"), archive};
    a += r.only;
    a << target + QLatin1Char('/');
    c.program = QStringLiteral("unrar");
    c.args = a;
    c.maxOkCode = 1;
    break;
  }
  case Kind::SevenZ: {
    QStringList a{QStringLiteral("x"), QStringLiteral("-y")};
    if (!pw) {
      a << QStringLiteral("-bso0");
    }
    a << QStringLiteral("-bsp1") << QStringLiteral("-aos") << QStringLiteral("-o") + target << archive;
    a += r.only;
    c.program = sevenZip();
    c.args = a;
    c.maxOkCode = 1;
    c.percent = true;
    break;
  }
  case Kind::Bare: {
    const QString out = uniqueName(target, name.left(name.size() - e.size()), QString());
    c.program = e == QLatin1String(".gz")    ? QStringLiteral("gzip")
                : e == QLatin1String(".xz")  ? QStringLiteral("xz")
                : e == QLatin1String(".bz2") ? QStringLiteral("bzip2")
                                             : QStringLiteral("zstd");
    c.args = QStringList{QStringLiteral("-dc"), archive};
    c.stdoutFile = out;
    c.partial = out; // removed if the job fails or is cancelled
    break;
  }
  case Kind::Tar: {
    QStringList a{QStringLiteral("-xf"), archive, QStringLiteral("-C"), target, QStringLiteral("-k")};
    if (!r.only.isEmpty()) {
      a << QStringLiteral("--") << r.only;
    }
    c.program = QStringLiteral("bsdtar");
    c.args = a;
    break;
  }
  }
  return c;
}

// The first attempt is without a password. If the archive is encrypted (or the password was wrong),
// the window is asked to show a password card; the answer comes back through submitPassword().
void ArchiveManager::runExtraction(const Extraction &r, const QByteArray &password) {
  OperationQueue::Command c = extractCommand(r, password);
  c.finish = [this, r, tried = !password.isEmpty()](bool ok, bool needPassword) {
    if (needPassword) {
      const int token = nextToken_++;
      waiting_.insert(token, r);
      emit passwordRequested(token, QFileInfo(r.archive).fileName(), tried);
      return;
    }
    if (r.after) {
      r.after(ok);
    }
  };
  queue_->enqueueCommand(c);
}

void ArchiveManager::submitPassword(int token, const QString &password) {
  const Extraction r = waiting_.take(token);
  if (!r.archive.isEmpty()) {
    runExtraction(r, password.toUtf8());
  }
}

void ArchiveManager::cancelPassword(int token) {
  const Extraction r = waiting_.take(token);
  if (!r.archive.isEmpty() && r.after) {
    r.after(false);
  }
}

void ArchiveManager::extract(const QStringList &archives, const QString &destDir, bool intoNewFolder) {
  for (const QString &a : archives) {
    Extraction r;
    r.archive = a;
    r.target = intoNewFolder ? uniqueName(destDir, baseName(QFileInfo(a).fileName()), QString()) : destDir;
    r.fresh = intoNewFolder;
    runExtraction(r, {});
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
  Extraction r;
  r.archive = archive;
  r.target = dir;
  r.fresh = true;
  r.silent = true; // the result is the opened folder, not a message
  r.after = [this, marker, root, archive, dir, tag](bool ok) {
    if (!ok) {
      QDir(root).removeRecursively();
      return;
    }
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
  };
  runExtraction(r, {});
}

void ArchiveManager::compress(const QStringList &paths, const QString &outDir, const QString &stem,
                              const QString &formatId, int level, const QByteArray &password) {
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
  const bool isZip = f->id == QLatin1String("zip");
  const bool is7z = f->id == QLatin1String("7z");
  const bool pw = !password.isEmpty() && (isZip || is7z);

  OperationQueue::Command c;
  c.title = tr("Compressing to %1").arg(fn);
  c.okText = tr("Created %1").arg(fn);
  c.failText = tr("Could not create %1").arg(fn);
  c.failName = fn;
  c.workDir = QFileInfo(paths.first()).absolutePath();
  c.measure = paths; // the progress: how much of the source has been read
  c.partial = tmp;
  c.renameTo = finalPath;
  if (pw) { // both go through 7z: AES-256; the password is typed into its prompt, not given in the arguments
    c.program = sevenZip();
    c.password = password;
    c.maxOkCode = 1;
    c.percent = true;
    if (isZip) {
      c.args = QStringList{QStringLiteral("a"), QStringLiteral("-tzip"), QStringLiteral("-bsp1"), QStringLiteral("-y"),
                           QStringLiteral("-mx=") + n, QStringLiteral("-mem=AES256"), QStringLiteral("-p"), tmp};
    } else {
      c.args = QStringList{QStringLiteral("a"), QStringLiteral("-bsp1"), QStringLiteral("-y"),
                           QStringLiteral("-mx=") + n, QStringLiteral("-p"), tmp}; // names stay readable: the archive opens as a folder
    }
  } else if (isZip) {
    c.program = QStringLiteral("zip");
    c.args = QStringList{QStringLiteral("-r"), QStringLiteral("-q"), QStringLiteral("-y"), QLatin1Char('-') + n, tmp};
  } else if (is7z) {
    c.program = sevenZip();
    c.args = QStringList{QStringLiteral("a"), QStringLiteral("-bso0"), QStringLiteral("-bsp1"), QStringLiteral("-y"),
                         QStringLiteral("-mx=") + n, tmp};
    c.maxOkCode = 1;
    c.percent = true;
  } else {
    c.program = QStringLiteral("tar");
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
      c.args << QStringLiteral("-I") << cmd;
    }
    c.args << QStringLiteral("-cf") << tmp;
  }
  c.args += names;
  queue_->enqueueCommand(c);
}

namespace {
QString normPath(QString p) {
  while (p.startsWith(QLatin1String("./"))) {
    p.remove(0, 2);
  }
  while (p.startsWith(QLatin1Char('/'))) {
    p.remove(0, 1);
  }
  while (p.endsWith(QLatin1Char('/'))) {
    p.chop(1);
  }
  return p;
}

// "7z l -slt": the items are in blocks of "Key = value" lines after the line of dashes.
QList<Entry> parse7z(const QString &text) {
  QList<Entry> out;
  const QStringList lines = text.split(QLatin1Char('\n'));
  qsizetype i = 0;
  for (; i < lines.size(); ++i) {
    if (lines[i].startsWith(QLatin1String("----------"))) {
      ++i;
      break;
    }
  }
  Entry cur;
  bool have = false;
  const auto flush = [&] {
    cur.path = normPath(cur.path);
    if (have && !cur.path.isEmpty()) {
      out.push_back(cur);
    }
    cur = Entry();
    have = false;
  };
  for (; i < lines.size(); ++i) {
    QString l = lines[i];
    if (l.endsWith(QLatin1Char('\r'))) {
      l.chop(1);
    }
    if (l.isEmpty()) {
      flush();
      continue;
    }
    const qsizetype eq = l.indexOf(QLatin1String(" = "));
    if (eq < 0) {
      continue;
    }
    const QString key = l.left(eq);
    const QString val = l.mid(eq + 3);
    if (key == QLatin1String("Path")) {
      cur.path = val;
      have = true;
    } else if (key == QLatin1String("Folder")) {
      cur.dir = cur.dir || val == QLatin1String("+");
    } else if (key == QLatin1String("Size")) {
      cur.size = val.isEmpty() ? -1 : val.toLongLong();
    } else if (key == QLatin1String("Modified")) {
      cur.time = QDateTime::fromString(val.left(19), QStringLiteral("yyyy-MM-dd HH:mm:ss"));
    } else if (key == QLatin1String("Attributes") && val.startsWith(QLatin1Char('D'))) {
      cur.dir = true;
    }
  }
  flush();
  return out;
}

// "bsdtar -tvf" (the dates are in the C locale): -rw-r--r--  0 user group  1234 Nov 28 11:50 path/file
QList<Entry> parseTar(const QString &text) {
  static const QRegularExpression re(QStringLiteral(
      "^([-dlbcpsh])\\S*\\s+\\d+\\s+\\S+\\s+\\S+\\s+(\\d+)\\s+([A-Z][a-z]{2})\\s+(\\d{1,2})\\s+(\\d{1,2}:\\d{2}|\\d{4})\\s+(.*)$"));
  QList<Entry> out;
  const QDate today = QDate::currentDate();
  for (QString l : text.split(QLatin1Char('\n'))) {
    if (l.endsWith(QLatin1Char('\r'))) {
      l.chop(1);
    }
    const QRegularExpressionMatch m = re.match(l);
    if (!m.hasMatch()) {
      continue;
    }
    Entry e;
    QString name = m.captured(6);
    const qsizetype arrow = name.indexOf(QLatin1String(" -> "));
    if (m.captured(1) == QLatin1String("l") && arrow > 0) {
      name = name.left(arrow);
    }
    const qsizetype link = name.indexOf(QLatin1String(" link to "));
    if (link > 0) {
      name = name.left(link);
    }
    e.path = normPath(name);
    e.dir = m.captured(1) == QLatin1String("d");
    e.size = m.captured(2).toLongLong();
    const QString when = m.captured(5);
    if (when.contains(QLatin1Char(':'))) { // no year: this year, or the last one for a date in the future
      QDate d = QLocale::c().toDate(m.captured(3) + QLatin1Char(' ') + m.captured(4) + QLatin1Char(' ') +
                                        QString::number(today.year()),
                                    QStringLiteral("MMM d yyyy"));
      if (d.isValid() && d > today.addDays(1)) {
        d = d.addYears(-1);
      }
      e.time = QDateTime(d, QTime::fromString(when, QStringLiteral("H:mm")));
    } else {
      e.time = QDateTime(QLocale::c().toDate(m.captured(3) + QLatin1Char(' ') + m.captured(4) + QLatin1Char(' ') + when,
                                             QStringLiteral("MMM d yyyy")),
                         QTime(0, 0));
    }
    if (!e.path.isEmpty()) {
      out.push_back(e);
    }
  }
  return out;
}
} // namespace

void ArchiveManager::list(const QString &archive, qulonglong tag) {
  const QString name = QFileInfo(archive).fileName();
  const QString e = matchExt(name);
  if (kindOf(name) == Kind::Bare) { // one compressed file: the listing is its name
    Entry one;
    one.path = name.left(name.size() - e.size());
    one.size = -1;
    emit listed(archive, QList<Entry>{one}, QString(), tag);
    return;
  }
  const bool use7z = kindOf(name) != Kind::Tar || e == QLatin1String(".zip") || e == QLatin1String(".jar") ||
                     e == QLatin1String(".iso");
  const QString program = use7z ? sevenZip() : QStringLiteral("bsdtar");
  const QStringList args = use7z ? QStringList{QStringLiteral("l"), QStringLiteral("-slt"), archive}
                                 : QStringList{QStringLiteral("-tvf"), archive};

  auto *p = new QProcess(this);
  auto out = std::make_shared<QByteArray>();
  QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
  env.insert(QStringLiteral("LC_TIME"), QStringLiteral("C")); // fixed date format of bsdtar; names stay in UTF-8
  p->setProcessEnvironment(env);
  p->setStandardInputFile(QProcess::nullDevice()); // a password prompt (encrypted names) must fail, not hang
  connect(p, &QProcess::readyReadStandardOutput, this, [p, out] { out->append(p->readAllStandardOutput()); });
  connect(p, &QProcess::errorOccurred, this, [this, p, archive, tag](QProcess::ProcessError err) {
    if (err == QProcess::FailedToStart) {
      emit listed(archive, {}, p->errorString(), tag);
      p->deleteLater();
    }
  });
  connect(p, &QProcess::finished, this, [this, p, out, archive, tag, use7z](int code, QProcess::ExitStatus) {
    out->append(p->readAllStandardOutput());
    const QString err = QString::fromUtf8(p->readAllStandardError()) + QString::fromUtf8(*out).right(2000);
    p->deleteLater();
    const QString text = QString::fromUtf8(*out);
    const QList<Entry> entries = use7z ? parse7z(text) : parseTar(text);
    QString error;
    if (entries.isEmpty() && code != 0) {
      const QString low = err.toLower();
      error = low.contains(QLatin1String("encrypted")) || low.contains(QLatin1String("break signaled")) ||
                      low.contains(QLatin1String("wrong password"))
                  ? tr("File names are encrypted: extract the archive to see them")
                  : tr("Could not read the archive");
    }
    emit listed(archive, entries, error, tag);
  });
  p->start(program, args);
}

void ArchiveManager::extractEntries(const QString &archive, const QString &destDir, const QStringList &inner) {
  Extraction r;
  r.archive = archive;
  r.target = destDir;
  r.only = inner;
  runExtraction(r, {});
}

void ArchiveManager::openEntry(const QString &archive, const QString &inner) {
  const QFileInfo fi(archive);
  const QByteArray id = (archive + QLatin1Char('|') + inner + QLatin1Char('|') + QString::number(fi.size()) +
                         QLatin1Char('|') + QString::number(fi.lastModified().toSecsSinceEpoch()))
                            .toUtf8();
  const QString key = QString::fromLatin1(QCryptographicHash::hash(id, QCryptographicHash::Sha1).toHex().left(12));
  const QString root = cacheRoot() + QStringLiteral("/open-") + key;
  const QString file = root + QLatin1Char('/') + inner;
  const QString marker = root + QStringLiteral("/.done");
  if (QFileInfo::exists(marker) && QFileInfo::exists(file)) {
    emit entryReady(file);
    return;
  }
  Extraction r;
  r.archive = archive;
  r.target = root;
  r.only = QStringList{inner};
  r.silent = true; // the result is the opened file, not a message
  r.after = [this, marker, file](bool ok) {
    if (!ok) {
      return;
    }
    QFile f(marker);
    if (f.open(QIODevice::WriteOnly)) {
      f.close();
    }
    emit entryReady(file);
  };
  runExtraction(r, {});
}