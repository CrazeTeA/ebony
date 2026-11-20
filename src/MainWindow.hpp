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

class Banner;
class FileSystemPane;
class CommandPalette;
class OperationQueue;
class OperationsPanel;
class Sidebar;
class PreviewPanel;
class TabbedPane;
class QPushButton;
class QSplitter;
class QTimer;

using DriveList = QList<QPair<QString, QString>>; // (метка, точка монтирования)

class MainWindow : public QMainWindow {
  Q_OBJECT
public:
  MainWindow();

protected:
  void resizeEvent(QResizeEvent *) override;
  void mousePressEvent(QMouseEvent *) override; // боковые кнопки мыши: назад/вперёд

private:
  struct Layout {
    bool preview;
    bool sidebarVisible;
    bool sidebarCollapsed;
    bool compactCols;
  };
  // История переходов одной вкладки: back/forward + текущая папка.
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
  void updateActiveMarks();

  // Темы
  void switchTheme(const QString &name, bool animate = true);
  void cycleTheme();
  void rebuildThemeCommands();

  // Вкладки
  void wirePane(FileSystemPane *pane); // подключение сигналов новой вкладки
  TabbedPane *areaOf(FileSystemPane *pane) const;
  QList<FileSystemPane *> allPanes() const;
  void newTab();
  void closeTab();
  void reopenTab();
  void cycleTab(int step);
  void selectTab(int index);

  // Навигация, закладки, недавние
  void onPathChanged(FileSystemPane *pane, const QString &dir);
  void goBack();
  void goForward();
  void toggleBookmark();
  void loadStore();
  void saveStore() const;

  // Файловые операции
  QStringList clipboardPaths(bool *cut) const;
  void copySelection(bool cut);
  void pasteClipboard();
  void pasteAsSymlinks();
  void deleteSelection(bool permanent);
  void handleDrop(const QStringList &paths, const QString &destDir, int action); // Drag and Drop
  void runInstant(const QString &busyText, const QString &doneText,
                  std::function<mango::fileops::OpResult()> job);

  Sidebar *sidebar_ = nullptr;
  QSplitter *panes_ = nullptr;
  QSplitter *root_ = nullptr;
  TabbedPane *areaL_ = nullptr; // левая область с вкладками
  TabbedPane *areaR_ = nullptr; // правая (dual pane)
  FileSystemPane *active_ = nullptr; // текущая вкладка активной области
  PreviewPanel *preview_ = nullptr;
  CommandPalette *palette_ = nullptr;
  Banner *banner_ = nullptr;
  OperationQueue *queue_ = nullptr;
  OperationsPanel *ops_ = nullptr;
  QPushButton *themeChip_ = nullptr; // название темы в правом нижнем углу
  QTimer *drivesTimer_ = nullptr;
  QFutureWatcher<DriveList> drivesWatcher_;
  QFutureWatcher<mango::fileops::OpResult> opWatcher_; // быстрые операции (корзина)
  DriveList drives_;
  QHash<FileSystemPane *, History> history_;
  QStringList bookmarks_; // абсолютные пути; хранятся в QSettings
  QStringList recents_;   // последние посещённые папки, новые первыми
  QString opDoneText_;
  bool navigating_ = false;     // true, пока идёт переход по истории (не пишем его в историю)
  bool compact_ = false;        // узкий режим таблицы; применяется и к новым вкладкам
  bool themeAnimating_ = false; // идёт анимация смены темы
  bool userPreview_ = true;
  bool userSidebar_ = true;
  bool grid_ = false;
};