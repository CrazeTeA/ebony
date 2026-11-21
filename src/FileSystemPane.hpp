#pragma once
#include <QChar>
#include <QFrame>
#include <QFutureWatcher>
#include <QHash>
#include <QPoint>
#include <QString>
#include <QStringList>
#include <QThreadPool>
#include <atomic>

class QAbstractItemView;
class QFileSystemModel;
class QTreeView;
class QListView;
class QStackedWidget;
class QLineEdit;
class BreadcrumbBar;
class QLabel;
class QModelIndex;
class QTimer;

struct GitInfo {
  QString root, branch;
  QHash<QString, QChar> status;
};

class FileSystemPane : public QFrame {
  Q_OBJECT
public:
  explicit FileSystemPane(QWidget *parent = nullptr);
  ~FileSystemPane() override;
  void setPath(const QString &dir);
  QString path() const { return path_; }
  QString currentFile() const;
  QStringList selectedPaths() const; // selected items (or the current one if nothing is selected)
  QString summary() const { return summary_; }
  void setCompact(bool on);
  void setGridMode(bool on);
  void setActive(bool on);
  void focusView();
  void startFilter();
  void goUp();
  void renameCurrent();
  void newFolder();
  void newFile(); // empty file with a unique name, then inline rename
  void selectAllItems();

signals:
  void activated(FileSystemPane *self);
  void currentFileChanged(const QString &path);
  void pathChanged(const QString &dir);
  void summaryChanged(const QString &text);
  void copyRequested();
  void cutRequested();
  void pasteRequested();
  void pasteLinksRequested();
  void deleteRequested(bool permanent);
  // From the context menu:
  void openInNewTabRequested(const QString &dir);
  void openInOtherPaneRequested(const QString &dir);
  void bookmarkRequested();
  void openTerminalRequested(const QString &dir); // F4 or a menu item
  void message(const QString &text);              // short notification (banner)
  // Drag and Drop: files were dropped on the pane or on a folder inside it.
  // action is a Qt::DropAction (Copy / Move / Link) chosen by the keyboard modifiers.
  void dropRequested(const QStringList &paths, const QString &destDir, int action);

protected:
  bool eventFilter(QObject *, QEvent *) override;

private:
  QAbstractItemView *view() const;
  void openIndex(const QModelIndex &);
  void showContextMenu(const QPoint &viewportPos, const QPoint &globalPos);
  void refreshGit();
  void scanDirSizes();
  void updateSummary();
  void tryRestore(bool final);
  QString restoreTargetFor(const QString &newPath, const QString &oldPath) const;
  void sendKey(int key);
  void renameWhenVisible(const QString &path, int attempts);

  QString path_;
  QString summary_;
  QString pendingSelect_;             // what to select and reveal after the directory has loaded
  QHash<QString, QString> lastChild_; // directory -> last item selected in it
  QFileSystemModel *model_;
  QTreeView *tree_;
  QListView *grid_;
  QStackedWidget *stack_;
  BreadcrumbBar *crumbs_;
  QLabel *branch_;
  QLineEdit *filter_;
  QTimer *summaryTimer_;
  QHash<QString, QChar> git_;
  QHash<QString, qint64> dirSizes_; // path -> size; -1 unknown
  QThreadPool sizePool_;            // a single thread that computes folder sizes
  std::atomic<int> scanGen_{0};     // scan generation (cancels the scan when the folder changes)
  QFutureWatcher<GitInfo> gitWatcher_;
  bool gridMode_ = false;
  friend class FileDelegate;
};