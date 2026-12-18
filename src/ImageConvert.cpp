#include "ImageConvert.hpp"
#include "OperationQueue.hpp"
#include <QColorSpace>
#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QImage>
#include <QImageReader>
#include <QImageWriter>
#include <QPainter>
#include <QProcess>
#include <QSet>
#include <QStandardPaths>
#include <csignal>
#include <cstdio>

namespace mango::imageconv {
namespace {
volatile std::sig_atomic_t g_stop = 0;
void onSignal(int) { g_stop = 1; }

// A free name next to a taken one: name.png -> name_copy.png -> name_copy2.png
QString freePath(const QString &dir, const QString &stem, const QString &ext) {
  QString path = QDir(dir).filePath(stem + ext);
  for (int n = 1; QFileInfo::exists(path); ++n) {
    path = QDir(dir).filePath(stem + QStringLiteral("_copy") + (n > 1 ? QString::number(n) : QString()) + ext);
  }
  return path;
}

const QString &exiftool() {
  static const QString path = QStandardPaths::findExecutable(QStringLiteral("exiftool"));
  return path;
}

// The data of a photo (EXIF, GPS, dates, XMP) from the source into the new file. The picture has already been turned
// upright when it was read, so the orientation is reset. A format that cannot hold such data keeps nothing.
void copyMetadata(const QString &src, const QString &dst) {
  if (exiftool().isEmpty()) {
    return;
  }
  QProcess p;
  p.start(exiftool(), {QStringLiteral("-q"), QStringLiteral("-overwrite_original"), QStringLiteral("-TagsFromFile"), src,
                       QStringLiteral("-all:all"), QStringLiteral("-Orientation#=1"), dst});
  if (!p.waitForFinished(30000)) {
    p.kill();
    p.waitForFinished(1000);
  }
}

// "" = done, otherwise the reason.
QString convertOne(const QString &src, const QString &outDir, const Format &f, int quality, bool keepMeta) {
  QImageReader reader(src);
  reader.setAutoTransform(true); // the orientation from EXIF
  QImage img = reader.read();
  if (img.isNull()) {
    return reader.errorString();
  }
  if (!f.alpha && img.hasAlphaChannel()) { // a format without transparency: a white background
    QImage flat(img.size(), QImage::Format_RGB32);
    flat.fill(Qt::white);
    flat.setColorSpace(img.colorSpace()); // the color profile must not get lost
    {
      QPainter p(&flat);
      p.drawImage(0, 0, img);
    }
    img = flat;
  }
  const QFileInfo fi(src);
  const QString dir = outDir.isEmpty() ? fi.absolutePath() : outDir;
  const QString target = freePath(dir, fi.completeBaseName(), f.ext);
  const QString part = target + QStringLiteral(".ebony-part"); // the real name appears only when the file is complete
  QImageWriter writer(part, f.writer);
  if (f.lossy) {
    writer.setQuality(quality);
  }
  if (!writer.write(img)) {
    const QString why = writer.errorString();
    QFile::remove(part);
    return why;
  }
  if (keepMeta) {
    copyMetadata(src, part);
  }
  if (!QFile::rename(part, target)) {
    QFile::remove(part);
    return QStringLiteral("cannot create ") + target;
  }
  if (keepMeta) { // the file is as old as the photo
    QFile out(target);
    if (out.open(QIODevice::ReadWrite)) {
      out.setFileTime(fi.lastModified(), QFileDevice::FileModificationTime);
    }
  }
  return QString();
}
} // namespace

const QList<Format> &formats() {
  static const QList<Format> list = [] {
    const QList<QByteArray> writable = QImageWriter::supportedImageFormats();
    QList<Format> out;
    const auto add = [&](const char *id, const char *label, const char *writer, bool lossy, bool alpha, int quality) {
      if (!writable.contains(QByteArray(writer))) {
        return;
      }
      Format f;
      f.id = QString::fromLatin1(id);
      f.label = QString::fromLatin1(label);
      f.ext = QLatin1Char('.') + f.id;
      f.writer = QByteArray(writer);
      f.lossy = lossy;
      f.alpha = alpha;
      f.defQuality = quality;
      out.append(f);
    };
    add("png", "PNG", "png", false, true, 0);
    add("jpg", "JPG", "jpeg", true, false, 90);
    add("webp", "WebP", "webp", true, true, 85);
    add("avif", "AVIF", "avif", true, true, 60);
    add("tiff", "TIFF", "tiff", false, true, 0);
    add("bmp", "BMP", "bmp", false, true, 0);
    return out;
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

bool isImage(const QString &path) {
  static const QSet<QString> readable = [] {
    QSet<QString> s;
    for (const QByteArray &b : QImageReader::supportedImageFormats()) {
      s.insert(QString::fromLatin1(b).toLower());
    }
    return s;
  }();
  const QFileInfo fi(path);
  return fi.isFile() && readable.contains(fi.suffix().toLower());
}

QStringList images(const QStringList &paths) {
  QStringList out;
  for (const QString &p : paths) {
    if (isImage(p)) {
      out << p;
    }
  }
  return out;
}

bool canKeepMetadata() { return !exiftool().isEmpty(); }

int enqueue(OperationQueue *queue, const QStringList &paths, const QString &formatId, int quality, bool keepMeta) {
  const Format *f = formatById(formatId);
  if (queue == nullptr || f == nullptr || paths.isEmpty()) {
    return 0;
  }
  QString exe = QCoreApplication::applicationFilePath();
  if (!QFileInfo::exists(exe)) { // the program was reinstalled while it runs
    exe = QStandardPaths::findExecutable(QStringLiteral("ebony"));
  }
  OperationQueue::Command c;
  c.program = exe;
  c.args = QStringList{QStringLiteral("--convert-images"), f->id, QString::number(quality), QStringLiteral("-"),
                      QString::fromLatin1(keepMeta ? "meta" : "nometa")} + paths;
  c.measure = paths; // the size of the job: the bytes of the pictures
  c.percent = true;  // the converter prints "NN%" after every picture
  c.title = paths.size() == 1 ? QObject::tr("Converting: %1 → %2").arg(QFileInfo(paths.first()).fileName(), f->label)
                              : QObject::tr("Converting: %1 images → %2").arg(paths.size()).arg(f->label);
  c.okText = QObject::tr("Converted to %1").arg(f->label);
  c.failText = QObject::tr("Conversion failed");
  return queue->enqueueCommand(c);
}

int runCli(int argc, char **argv) {
  QCoreApplication app(argc, argv); // the image plugins are found through it; no window, no display needed
  QImageReader::setAllocationLimit(0); // big photos are normal here
  const QStringList a = app.arguments();
  if (a.size() < 7) {
    std::fprintf(stderr, "Error: usage: --convert-images <format> <quality> <outDir|-> <meta|nometa> <files...>\n");
    return 2;
  }
  const Format *f = formatById(a[2]);
  if (f == nullptr) {
    std::fprintf(stderr, "Error: this image format cannot be written here: %s\n", a[2].toUtf8().constData());
    return 2;
  }
  const int quality = std::clamp(a[3].toInt(), 1, 100);
  const QString outDir = a[4] == QLatin1String("-") ? QString() : a[4];
  std::signal(SIGTERM, onSignal); // cancel: the picture in work is finished, then the process ends
  std::signal(SIGINT, onSignal);

  const bool keepMeta = a[5] == QLatin1String("meta");
  const QStringList files = a.mid(6);
  qint64 total = 0;
  for (const QString &p : files) {
    total += QFileInfo(p).size();
  }
  total = std::max<qint64>(total, 1);
  qint64 done = 0;
  int failed = 0;
  for (const QString &p : files) {
    if (g_stop != 0) {
      break;
    }
    const QString why = convertOne(p, outDir, *f, quality, keepMeta);
    if (!why.isEmpty()) {
      ++failed;
      std::fprintf(stderr, "Error: %s: %s\n", QFileInfo(p).fileName().toUtf8().constData(), why.toUtf8().constData());
    }
    done += QFileInfo(p).size();
    std::printf("%d%%\n", static_cast<int>(std::min<qint64>(100, done * 100 / total)));
    std::fflush(stdout);
  }
  return g_stop != 0 ? 143 : (failed > 0 ? 1 : 0);
}
} // namespace mango::imageconv
