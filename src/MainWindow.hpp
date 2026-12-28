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
class QVariantAnimation;

using DriveList = QList<QPair<QString, QString>>; // (label, mount point)

class MainWindow : public QMainWindow {
  Q_OBJECT
public:
  MainWindow();
  // Opens folders (or the folders of files, with the file selected) in tabs. startup=true: the first path
  // replaces the current folder instead of opening a tab. Also called when a second launch hands over paths.
  void openPaths(const QStringList &paths, bool startup);
  void convertImages(const QStringList &paths); // "Convert image...": the card, then a job of the operation queue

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
  void applyLayoutBase(); // the usual layout; applyLayout() adds the zen mode on top of it
  void applyZen();
  void setZen(bool on);
  void setZenNow(bool on);
  void zenPoll();
  void zenFlash();
  void placeZenSidebar();
  QRect zenSideRect(double t) const; // where the floating sidebar is when it is t (0..1) out
  void zenSideFrame();
  void zenGo(int part, bool on);
  void zenApply();
  void zenSetGap(int w);
  void zenEndTrans();
  void toggleDual();
  void rebuildSidebar();
  void registerBookmarks();
  void rebuildRecents();
  void refreshDrives();
  void ejectDrive(const QString &mountPoint); // unmounts the whole drive and switches it off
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

  // Zen mode: only the file list; the sidebar, tabs, status bar and preview appear at the edges of the window.
  bool zen_ = false;
  bool zenTrans_ = false;      // the panels slide in or out: the list follows them
  QWidget *zenGap_ = nullptr;  // keeps the room of the sidebar in the layout while it slides
  bool zenLeaving_ = false; // the panels are sliding back before the mode is left
  QTimer *zenTimer_ = nullptr;
  QWidget *sidebarHome_ = nullptr; // the widget whose layout holds the sidebar while it does not float
  int zenSideW_ = 220;
  QLabel *zenSlide_ = nullptr; // a picture of the sidebar: it is what slides, the sidebar itself is too heavy to move
  QVariantAnimation *zenAnim_[2] = {nullptr, nullptr}; // the slide of the sidebar and of the top part
  double zenT_[2] = {0.0, 0.0};                        // how far each of them is out: 0 = hidden, 1 = shown
  int zenHold_ = 0; // ticks the top part stays after a tab was opened or switched
  bool zenShown_[4] = {false, false, false, false}; // sidebar, tabs, status bar, preview
  int zenTicks_[4] = {0, 0, 0, 0};                  // > 0: the cursor is in the zone, < 0: out of it
};