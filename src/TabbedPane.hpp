#pragma once
#include <QList>
#include <QStringList>
#include <QWidget>
#include <functional>

class FileSystemPane;
class QTabWidget;

// Панель с вкладками: каждая вкладка — отдельный FileSystemPane со своей историей.
// В dual-режиме таких областей две (левая и правая), набор вкладок у каждой свой.
class TabbedPane : public QWidget {
  Q_OBJECT
public:
  // wire вызывается для каждой новой панели: окно подключает к ней свои сигналы.
  using Wire = std::function<void(FileSystemPane *)>;
  explicit TabbedPane(Wire wire, QWidget *parent = nullptr);

  FileSystemPane *current() const;
  QList<FileSystemPane *> panes() const;
  int count() const;
  int currentIndex() const;

  FileSystemPane *addTab(const QString &path); // path пуст = домашняя папка
  bool closeTab(int index);                    // false, если вкладка последняя
  bool closeCurrent() { return closeTab(currentIndex()); }
  bool reopenClosed();
  void selectTab(int index);
  void cycle(int step);
  void setBarHidden(bool hidden); // zen mode: the tab bar is shown only while peekBar(true)
  void peekBar(bool show);
  void setBarReveal(double t); // zen mode: 0 = hidden ... 1 = the full height

signals:
  void currentPaneChanged(FileSystemPane *pane);
  void paneRemoved(FileSystemPane *pane); // до фактического удаления: можно почистить внешние ссылки

protected:
  bool eventFilter(QObject *, QEvent *) override;

private:
  FileSystemPane *paneAt(int index) const;
  QTabWidget *tabs_;
  Wire wire_;
  bool barHidden_ = false;
  QStringList closed_; // пути закрытых вкладок, последние первыми
};