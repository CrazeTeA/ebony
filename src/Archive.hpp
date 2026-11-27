#pragma once
#include "OperationQueue.hpp"
#include <QList>
#include <QObject>
#include <QString>
#include <QStringList>

namespace mango::archive {
struct Format {
  QString id;    // "zip", "7z", "tar.gz", ...
  QString label; // shown on the chip
  QString ext;   // ".zip", ".tar.gz"
  int minLevel = 0;
  int maxLevel = 0; // minLevel == maxLevel: the format has no level
  int defLevel = 0;
};

bool isArchive(const QString &path);           // by the name, and it must be a file
QString baseName(const QString &fileName);     // "photos.tar.gz" -> "photos"
QString defaultStem(const QStringList &paths); // a good name for a new archive of these items
const QList<Format> &formats();                // only the formats whose tools are installed
const Format *formatById(const QString &id);
// If dir is the root of an archive opened by ArchiveManager::browse, the archive it came from; otherwise "".
QString sourceOf(const QString &dir);
} // namespace mango::archive

// Builds the archiver commands and hands them to the operation queue (progress, pause, cancel in its panel).
class ArchiveManager : public QObject {
  Q_OBJECT
public:
  explicit ArchiveManager(OperationQueue *queue, QObject *parent = nullptr);

  // intoNewFolder: every archive goes to its own new folder "<destDir>/<archive name>/"; otherwise straight to destDir.
  void extract(const QStringList &archives, const QString &destDir, bool intoNewFolder);
  // Extracts to a temporary folder (cached) and emits browseReady(folder, tag).
  // tag is returned in browseReady (the window uses it to remember which pane asked; 0 = none).
  void browse(const QString &archive, qulonglong tag = 0);
  void compress(const QStringList &paths, const QString &outDir, const QString &stem, const QString &formatId,
                int level);

signals:
  void done(const QString &text, bool ok); // only problems found before a job is queued
  void browseReady(const QString &folder, qulonglong tag);

private:
  OperationQueue::Command extractCommand(const QString &archive, const QString &target, bool fresh) const;

  OperationQueue *queue_;
  bool pruned_ = false;
};