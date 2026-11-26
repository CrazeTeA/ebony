#pragma once
#include <QList>
#include <QObject>
#include <QQueue>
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

bool isArchive(const QString &path);           // by the name, and it must be a file
QString baseName(const QString &fileName);     // "photos.tar.gz" -> "photos"
QString defaultStem(const QStringList &paths); // a good name for a new archive of these items
const QList<Format> &formats();                // only the formats whose tools are installed
const Format *formatById(const QString &id);
// If dir is the root of an archive opened by ArchiveManager::browse, the archive it came from; otherwise "".
QString sourceOf(const QString &dir);
} // namespace mango::archive

// Runs archive tools one at a time in the background and reports through signals (a banner in the window).
class ArchiveManager : public QObject {
  Q_OBJECT
public:
  explicit ArchiveManager(QObject *parent = nullptr);

  // intoNewFolder: every archive goes to its own new folder "<destDir>/<archive name>/"; otherwise straight to destDir.
  void extract(const QStringList &archives, const QString &destDir, bool intoNewFolder);
  // Extracts to a temporary folder (cached) and emits browseReady(folder, tag).
  // tag is returned in browseReady (the window uses it to remember which pane asked; 0 = none).
  void browse(const QString &archive, qulonglong tag = 0);
  void compress(const QStringList &paths, const QString &outDir, const QString &stem, const QString &formatId,
                int level);

signals:
  void busy(const QString &text);
  void done(const QString &text, bool ok);
  void browseReady(const QString &folder, qulonglong tag);

private:
  struct Job {
    QString title, okText, failText;
    QString program;
    QStringList args;
    QString workDir;
    QString stdoutFile;  // the program output goes to this file (single compressed files)
    int maxOkCode = 0;   // 7z and unrar return 1 for warnings
    bool silent = false; // no message on success
    std::function<bool()> prepare;
    std::function<void(bool)> finish;
  };
  Job extractJob(const QString &archive, const QString &target) const;
  void enqueue(Job job);
  void startNext();
  void finishJob(const Job &job, bool ok, const QString &err);

  QQueue<Job> queue_;
  bool running_ = false;
  bool pruned_ = false;
};