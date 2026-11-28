#pragma once
#include "OperationQueue.hpp"
#include <QByteArray>
#include <QDateTime>
#include <QHash>
#include <QList>
#include <QObject>
#include <QString>
#include <QStringList>
#include <functional>

namespace mango::archive {
struct Format {
  QString id;    // "zip", "7z", "tar.gz", ...
  QString label; // shown on the chip
  QString ext;   // ".zip", ".tar.gz"
  int minLevel = 0;
  int maxLevel = 0; // minLevel == maxLevel: the format has no level
  int defLevel = 0;
};

// One item of an archive listing.
struct Entry {
  QString path; // inside the archive: "dir/sub/file", no leading or trailing slash
  bool dir = false;
  qint64 size = -1;
  QDateTime time;
};

struct Split {
  QString archive; // the archive file
  QString inner;   // the path inside it ("" = the root)
};

bool isArchive(const QString &path);           // by the name, and it must be a file
QString baseName(const QString &fileName);     // "photos.tar.gz" -> "photos"
QString defaultStem(const QStringList &paths); // a good name for a new archive of these items
const QList<Format> &formats();                // only the formats whose tools are installed
const Format *formatById(const QString &id);
// If dir is the root of an archive opened by ArchiveManager::browse, the archive it came from; otherwise "".
QString sourceOf(const QString &dir);
// "/home/u/Downloads/a.7z/docs/x" -> archive "/home/u/Downloads/a.7z", inner "docs/x".
// The path of the archive file itself gives an empty inner.
bool splitVirtual(const QString &path, Split *out);
} // namespace mango::archive

// Builds the archiver commands and hands them to the operation queue (progress, pause, cancel in its panel).
class ArchiveManager : public QObject {
  Q_OBJECT
public:
  explicit ArchiveManager(OperationQueue *queue, QObject *parent = nullptr);

  // intoNewFolder: every archive goes to its own new folder "<destDir>/<archive name>/"; otherwise straight to destDir.
  void extract(const QStringList &archives, const QString &destDir, bool intoNewFolder);
  // Only the given items of an archive (paths inside it).
  void extractEntries(const QString &archive, const QString &destDir, const QStringList &inner);
  // One file of an archive goes to a temporary folder; entryReady() then gives its path.
  void openEntry(const QString &archive, const QString &inner);
  // The listing of an archive without extracting it; the answer is listed(). tag is returned as is.
  void list(const QString &archive, qulonglong tag);
  // Extracts to a temporary folder (cached) and emits browseReady(folder, tag).
  void browse(const QString &archive, qulonglong tag = 0);
  // password (zip and 7z only): the archive is encrypted with AES-256.
  void compress(const QStringList &paths, const QString &outDir, const QString &stem, const QString &formatId,
                int level, const QByteArray &password = {});
  // The answer to passwordRequested: the password, or a cancel.
  void submitPassword(int token, const QString &password);
  void cancelPassword(int token);

signals:
  void done(const QString &text, bool ok); // only problems found before a job is queued
  void browseReady(const QString &folder, qulonglong tag);
  void passwordRequested(int token, const QString &archiveName, bool wrong);
  void listed(const QString &archive, const QList<mango::archive::Entry> &entries, const QString &error,
              qulonglong tag);
  void entryReady(const QString &path);

private:
  struct Extraction {
    QString archive;
    QString target;
    QStringList only;    // extract only these items (paths inside the archive); empty = everything
    bool fresh = false;  // the folder is made for this job (removed if it fails)
    bool silent = false; // no message on success
    std::function<void(bool)> after;
  };
  OperationQueue::Command extractCommand(const Extraction &r, const QByteArray &password) const;
  void runExtraction(const Extraction &r, const QByteArray &password);

  OperationQueue *queue_;
  bool pruned_ = false;
  int nextToken_ = 1;
  QHash<int, Extraction> waiting_; // extractions that wait for a password
};