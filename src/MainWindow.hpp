#pragma once
#include "FileOps.hpp"
#include <QFutureWatcher>
#include <QHash>
#include <QList>
#include <QMainWindow>
#include <QPair>
#include <QString>
#include <QStringList>
#include <functional>

class ArchiveManager;
class Banner;
class FileSystemPane;
class CommandPalette;
class OperationQueue;
class OperationsPanel;
class Sidebar;
class PluginManager;
class PreviewPanel;
class TabbedPane;
class QPushButton;
class QLabel;
class QSplitter;
class QTimer;

using DriveList = QList<QPair<QString, QString>>; // (label, mount point)

class MainWindow : public QMainWindow {
  Q_OBJECT
public:
  MainWindow();
  // Opens folders (or the folders of files, with the file selected) in tabs. startup=true: the first path
  // replaces the current folder instead of opening a tab. Also called when a second launch hands over paths.
  void openPaths(const QStringList &paths, bool startup);

protected:
  void resizeEvent(QResizeEvent *) override;
  void mousePressEvent(QMouseEvent *) override; // mouse side buttons: back / forward

private:
  struct Layout {
    bool preview;
    bool sidebarVisible;
    bool sidebarCollapsed;
    bool compactCols;
  };
  // Navigation history of one tab: back/forward + the current folder.
  struct History {
    QStringList back;
    QStringList fwd;
    QString cur;
  };
  static Layout layoutFor(int width, bool userPreview, bool userSidebar);
  void applyLayout();
  void toggleDual();
  void rebuildSidebar();
  void registerBookmarks();
  void rebuildRecents();
  void refreshDrives();
  void setupCommands();
  void setActivePane(FileSystemPane *pane);
  void toggleVim();
  void updateActiveMarks();
  void openSettings();
  void onSettingChanged(const QString &key);
  void restartApp();

  // Themes
  void switchTheme(const QString &name, bool animate = true);
  void cycleTheme();
  void rebuildThemeCommands();

  // Tabs
  void wirePane(FileSystemPane *pane); // connects the signals of a new tab
  TabbedPane *areaOf(FileSystemPane *pane) const;
  QList<FileSystemPane *> allPanes() const;
  void newTab();
  void closeTab();
  void reopenTab();
  void cycleTab(int step);
  void selectTab(int index);
  void openTerminal(const QString &dir);
  bool isProtectedFolder(const QString &path) const;
  void trashFolder(const QString &path);

  // Navigation, bookmarks, recents
  void onPathChanged(FileSystemPane *pane, const QString &dir);
  void goBack();
  void goForward();
  void toggleBookmark();
  void loadStore();
  void saveStore() const;

  // File operations
  QStringList clipboardPaths(bool *cut) const;
  void copySelection(bool cut);
  void pasteClipboard();
  void pasteAsSymlinks();
  void deleteSelection(bool permanent);
  void restoreFromTrash();
  void emptyTrash();
  void handleDrop(const QStringList &paths, const QString &destDir, int action); // Drag and Drop
  void runInstant(const QString &busyText, const QString &doneText,
                  std::function<mango::fileops::OpResult()> job);
  // Archives: action = "list" (arg = pane id), "open-entry" (arg = path inside), "extract-entries",
  // "extract-folder", "extract-here", "extract-to" (arg = folder),
  // "compress" (arg = format id, empty = ask in a card).
  void onArchiveAction(FileSystemPane *pane, const QString &action, const QStringList &paths, const QString &arg);

  Sidebar *sidebar_ = nullptr;
  QSplitter *panes_ = nullptr;
  QSplitter *root_ = nullptr;
  TabbedPane *areaL_ = nullptr;      // left tab area
  TabbedPane *areaR_ = nullptr;      // right tab area (dual pane)
  FileSystemPane *active_ = nullptr; // current tab of the active area
  PreviewPanel *preview_ = nullptr;
  CommandPalette *palette_ = nullptr;
  Banner *banner_ = nullptr;
  OperationQueue *queue_ = nullptr;
  OperationsPanel *ops_ = nullptr;
  ArchiveManager *archives_ = nullptr; // extracting / compressing archives in the background
  PluginManager *plugins_ = nullptr;   // plugins from ~/.config/ebony/plugins
  QPushButton *themeChip_ = nullptr;   // theme name in the bottom-right corner
  QTimer *drivesTimer_ = nullptr;
  QFutureWatcher<DriveList> drivesWatcher_;
  QFutureWatcher<mango::fileops::OpResult> opWatcher_; // quick operations (trash)
  DriveList drives_;
  QHash<FileSystemPane *, History> history_;
  QStringList bookmarks_; // absolute paths; stored in QSettings
  QStringList recents_;   // recently visited folders, newest first
  QString opDoneText_;
  QLabel *vimChip_ = nullptr;
  bool navigating_ = false;     // true while moving through history (not recorded in history)
  bool compact_ = false;        // narrow table mode; applies to new tabs too
  bool themeAnimating_ = false; // the theme change animation is running
  bool userPreview_ = true;
  bool userSidebar_ = true;
  bool grid_ = false;
  bool vim_ = false;
};