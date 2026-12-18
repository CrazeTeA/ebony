#pragma once
#include <QByteArray>
#include <QList>
#include <QString>
#include <QStringList>

class OperationQueue;

// Converting pictures: the card asks for a format, the job runs in the operation queue as a separate process
// (this program started with --convert-images), so a broken image plugin cannot take the window down.
namespace mango::imageconv {
struct Format {
  QString id;        // "png", "jpg", ...
  QString label;     // on the chip
  QString ext;       // ".png"
  QByteArray writer; // the name of the format for QImageWriter
  bool lossy = false; // has a quality
  bool alpha = true;  // keeps transparency
  int defQuality = 90;
};

const QList<Format> &formats(); // only the formats Qt can write on this machine
const Format *formatById(const QString &id);
bool isImage(const QString &path);               // a file Qt can read (by the suffix)
QStringList images(const QStringList &paths);    // the readable ones among the paths
// exiftool is installed: the data of a photo (EXIF, GPS, dates) can be copied into the new file.
bool canKeepMetadata();
// Puts the conversion into the queue; returns the id of the job (0 = nothing to do).
int enqueue(OperationQueue *queue, const QStringList &paths, const QString &formatId, int quality, bool keepMeta);
// The converter process: ebony --convert-images <format> <quality> <outDir or -> <files...>.
int runCli(int argc, char **argv);
} // namespace mango::imageconv
