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
  QStringList selectedPaths() const; // выделенные (или текущий, если выделения нет)
  QString summary() const { return summary_; }
  void setCompact(bool on);
  void setGridMode(bool on);
  void setActive(bool on);
  void focusView();
  void startFilter();
  void goUp();
  void renameCurrent();
  void newFolder();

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
  // Из контекстного меню:
  void openInNewTabRequested(const QString &dir);
  void openInOtherPaneRequested(const QString &dir);
  void bookmarkRequested();
  void message(const QString &text); // короткое уведомление (баннер)
  // Drag and Drop: файлы сброшены на панель или на папку в ней.
  // action — Qt::DropAction (Copy / Move / Link), выбранное модификаторами клавиатуры.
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

  QString path_;
  QString summary_;
  QString pendingSelect_; // что выделить и показать после загрузки каталога
  QHash<QString, QString> lastChild_; // каталог -> последний выбранный в нём элемент
  QFileSystemModel *model_;
  QTreeView *tree_;
  QListView *grid_;
  QStackedWidget *stack_;
  BreadcrumbBar *crumbs_;
  QLabel *branch_;
  QLineEdit *filter_;
  QTimer *summaryTimer_;
  QHash<QString, QChar> git_;
  QHash<QString, qint64> dirSizes_; // путь -> размер; -1 неизвестно
  QThreadPool sizePool_;            // один поток для подсчёта размеров папок
  std::atomic<int> scanGen_{0};     // поколение сканирования (отмена при смене папки)
  QFutureWatcher<GitInfo> gitWatcher_;
  bool gridMode_ = false;
  friend class FileDelegate;
};