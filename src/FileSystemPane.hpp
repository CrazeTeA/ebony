#pragma once
#include <thread>
#include "Archive.hpp"
#include <QChar>
#include <QElapsedTimer>
#include <QFrame>
#include <QFutureWatcher>
#include <QHash>
#include <QItemSelection>
#include <QPoint>
#include <QSet>
#include <QString>
#include <QStringList>
#include <QThreadPool>
#include <atomic>
#include <functional>
#include <memory>
#include <QPersistentModelIndex>

class QAbstractItemView;
class QBoxLayout;
class QFileSystemModel;
class QSortFilterProxyModel;
class QTreeView;
class QListView;
class QStackedWidget;
class QLineEdit;
class BreadcrumbBar;
class QLabel;
class QModelIndex;
class QTimer;
class ResultModel;
class ResultDelegate;
class BandWidget;
class ArchiveView;
class QMenu;
class QPushButton;

namespace mango::search {
class Index;
class Search;
struct Snapshot;
} // namespace mango::search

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
  void showTag(const QString &tag); // lists the files of the home folder that have the tag
  void revealPath(const QString &path); // shows the folder of a file with the file selected
  QString path() const { return path_; }
  QString currentFile() const;
  QStringList selectedPaths() const; // selected items (or the current one if nothing is selected)
  QString summary() const { return summary_; }
  void setCompact(bool on);
  void applyViewOptions(); // icon size of the grid, columns of the list (Settings: view/iconSize, view/listStyle)
  void setGridMode(bool on);
  void releaseLater(); // closing a tab: the pane is deleted when its background work has stopped
  void setAddressHidden(bool hidden); // zen mode: the path bar and the git branch are out of the way
  int contentTop() const; // where the list starts (below the path bar), in the coordinates of the pane
  void setAddressFloating(bool on); // zen mode: the path bar floats over the list instead of taking room
  int topInset() const;             // where free room for floating things starts (below the path bar)
  void setAddressReveal(double t); // zen mode: 0 = the path bar is hidden ... 1 = its full height
  void peekAddress(bool show);        // ... and come back for a while
  bool addressEditing() const;        // the path is being typed
  void startAddressEdit();            // Ctrl+L: shows the path bar if it is hidden, then starts the input
  void setVimMode(bool on); // vim letters (hjkl, gg, G, v, Space) only while it is on
  void setActive(bool on);
  void focusView();
  void startFilter(); // opens the search bar (kept under the old name for the command palette)
  void goUp();
  void renameCurrent();
  void newFolder();
  void newFile(); // empty file with a unique name, then inline rename
  void selectAllItems();
  // Picker mode: the pane lives in a file chooser. A file is picked instead of being opened; the actions that
  // change files are not connected there. pickedPaths() is the real selection (the current row does not count).
  void reload(); // read the folder again (F5)
  void setPickerMode(bool on);
  void setNameFilters(const QStringList &globs); // empty = all files; folders are always shown
  QStringList pickedPaths() const;
  // Plugins add items to the end of the context menu: (menu, selected paths, or none on empty space, current folder).
  static inline std::function<void(QMenu &, const QStringList &, const QString &)> menuExtender;
  // "Convert image..." of the context menu: the window opens the card (set in main.cpp).
  static inline std::function<void(const QStringList &)> convertImagesHook;
  // The answer to archiveAction("list"): the contents of an archive opened as a folder.
  void setArchiveEntries(const QString &archive, const QList<mango::archive::Entry> &entries, const QString &error);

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
  void pickActivated(const QString &path); // picker mode: Enter or a double click on a file
  void restoreRequested();    // trash: put the selected items back
  void emptyTrashRequested(); // trash: delete everything
  // From the context menu:
  void openInNewTabRequested(const QString &dir);
  void openInOtherPaneRequested(const QString &dir);
  void bookmarkRequested();
  void openTerminalRequested(const QString &dir); // F4 or a menu item
  void message(const QString &text);              // short notification (banner)
  void askRequested(const QString &text, const QString &acceptLabel, std::function<void()> onAccept); // a question in the banner
  void tagsChanged(); // a tag was made: the sidebar lists it
  void vimStateChanged(const QString &text); // "VIM", "VIM · MARK", "VIM · 3d" ...
  // Drag and Drop: files were dropped on the pane or on a folder inside it.
  // action is a Qt::DropAction (Copy / Move / Link) chosen by the keyboard modifiers.
  void dropRequested(const QStringList &paths, const QString &destDir, int action);
  // Archives: action = "list" (arg = pane id), "open-entry" (arg = path inside), "extract-entries",
  // "extract-folder", "extract-here", "extract-to" (arg = folder),
  // "compress" (arg = format id, empty = ask in a card).
  void archiveAction(const QString &action, const QStringList &paths, const QString &arg);

protected:
  bool eventFilter(QObject *, QEvent *) override;
  void showEvent(QShowEvent *) override;
  void resizeEvent(QResizeEvent *) override;

private:
  QAbstractItemView *view() const;
  // The views show a sorting proxy of the file system model; these helpers translate between the two.
  QString pathAt(const QModelIndex &viewIdx) const;
  bool isDirAt(const QModelIndex &viewIdx) const;
  QModelIndex viewIndexOf(const QString &path) const; // invalid if the item is not shown (yet)
  void openIndex(const QModelIndex &);
  void showContextMenu(const QPoint &viewportPos, const QPoint &globalPos);
  void executeSelected(); // vim x: run the selected files like "./file"
  void refreshGit();
  void placeAddress();
  void scanDirSizes();
  void updateSummary();
  void tryRestore(bool final);
  QString restoreTargetFor(const QString &newPath, const QString &oldPath) const;
  void sendKey(int key);
  void stepCursor(int key); // j / k / arrows keeping the marks or growing the visual range
  void renameWhenVisible(const QString &path, int attempts);
  void refreshCutMarks();
  void runBackground();   // git status and folder sizes, only for a visible pane, after the first frame
  void showProperties(const QStringList &paths = {});
  void transferTo(bool move); // "Copy to..." / "Move to..."
  void chooseApplication(const QStringList &paths);
  void extractTo(const QStringList &archives);
  void activatePath(const QString &path, bool isDir); // Enter / double click / "Open"
  bool inTrash() const;                                // the folder is the trash itself
  void updateTrashBar();
  // A sort order for every folder
  void applyFolderSort();
  void rememberFolderSort(int column, Qt::SortOrder order);
  // An archive as a folder (page 3 of the stack)
  bool inArchive() const;
  void openArchive(const QString &archive, const QString &inner);
  void leaveArchive();
  void showArchiveMenu(const QPoint &global);

  // Rubber-band selection in the list view
  bool handleBandEvent(QEvent *e);
  bool inBlankZone(const QModelIndex &idx, const QPoint &pos) const;
  void updateBand(const QPoint &vpPos);
  void finishBand();

  // Search
  void startSearch();
  void closeSearch(bool refocus);
  void onSearchTextChanged(const QString &text);
  void applySnapshot(const mango::search::Snapshot &snap);
  void openResult(const QModelIndex &idx, bool reveal);

  QString path_;
  QString summary_;
  QString pendingSelect_; // what to select and reveal after the directory has loaded
  bool selectFirst = false;
  QHash<QString, QString> lastChild_; // directory -> last item selected in it
  QFileSystemModel *model_;
  QSortFilterProxyModel *proxy_; // folders first, whatever the sort column
  QTreeView *tree_;
  QListView *grid_;
  QListView *results_;
  QStackedWidget *stack_; // 0 = list, 1 = grid, 2 = search results
  BreadcrumbBar *crumbs_;
  QLabel *branch_;
  QLineEdit *filter_; // the search field
  QTimer *summaryTimer_;
  QHash<QString, QChar> git_;
  QHash<QString, qint64> dirSizes_; // path -> size; -1 unknown
  QSet<QString> cutPaths_;          // paths cut to the clipboard (drawn dimmed until pasted)
  QSet<QString> copiedPaths_; // paths copied to the clipboard: drawn tinted until the clipboard changes
  QThreadPool sizePool_;            // a single thread that computes folder sizes
  std::atomic<int> scanGen_{0};     // scan generation (cancels the scan when the folder changes)
  QFutureWatcher<GitInfo> gitWatcher_;
  bool gridMode_ = false;
  bool addressHidden_ = false;
  double addressReveal_ = 1.0;
  bool addressFloating_ = false;
  QFrame *addressBox_ = nullptr;  // the card the path bar lives in while it floats
  QBoxLayout *addressRow_ = nullptr; // the row of the pane layout it has been taken from
  bool compact_ = false;       // narrow window: the Size and Date columns are hidden
  QElapsedTimer clickOpened_;  // a single click has just opened an item (see openIndex)
  QTimer *bgTimer_ = nullptr;
  bool gitDirty_ = false;
  bool sizesDirty_ = false;
  QString gitPath_; // the folder the running git query is about

  BandWidget *band_ = nullptr;
  QTimer *bandTimer_ = nullptr;
  bool bandPressed_ = false;
  bool bandActive_ = false;
  QPoint bandOrigin_;            // press position in content coordinates (viewport position + scroll offset)
  QString bandHitPath_;          // the row under the press ("" = empty space)
  Qt::KeyboardModifiers bandMods_;
  QItemSelection bandBase_;      // the selection that stays while Ctrl/Shift is held

  ResultModel *resultModel_;
  ResultDelegate *resultDelegate_;
  std::shared_ptr<mango::search::Index> index_; // index of the folder where the search was started
  std::unique_ptr<mango::search::Search> search_;
  int searchGen_ = 0;         // results of an outdated query are dropped
  bool searchActive_ = false; // the results page is shown
  std::jthread tagThread_;    // the walk behind showTag()
  QString searchSummary_;

  ArchiveView *archive_ = nullptr; // page 3: an archive shown as a folder
  QWidget *trashBar_ = nullptr;    // buttons over the list while the trash is open
  QPushButton *restoreBtn_ = nullptr;
  QPushButton *deleteBtn_ = nullptr; // "Delete permanently" for the selection, "Empty trash" with nothing selected

  bool applyingSort_ = false; // the header changed because of us, not because of the user

  bool pickerMode_ = false;
  int wheelZoom_ = 0; // Ctrl + wheel: the delta that has not made a whole step yet
  bool markMode_ = false;   // Space marked items: moving does not drop the selection
  bool vimMode_ = false;
  int vimCount_ = 0;   // the number typed before a command: 5j, 3dd, 12G
  QChar vimPending_;   // the first key of a two-key command: g, y, d
  bool vimMenuKeys_ = false; // the menu is opened with c: h j k l move in it
  void vimStatus();
  bool visualMode_ = false; // v: the selection is the range from the anchor
  QPersistentModelIndex visualAnchor_;

  friend class FileDelegate;
};