#pragma once
#include "Icons.hpp"
#include <QListWidget>

class Sidebar : public QListWidget {
  Q_OBJECT
public:
  explicit Sidebar(QWidget *parent = nullptr);
  void addSection(const QString &title);
  void addPlace(const QString &label, const QString &path, mango::icons::Kind kind);
  void setCollapsed(bool on); // режим одних иконок
  bool collapsed() const { return collapsed_; }
  void setCurrentPath(const QString &path); // подсветить место, если путь совпал
  int dropRow() const { return dropRow_; }  // строка под курсором при перетаскивании файлов (для подсветки)

  signals:
    void pathRequested(const QString &path);
  // Файлы сброшены на место/закладку/диск. action — Qt::DropAction (Copy / Move / Link).
  void filesDropped(const QStringList &paths, const QString &destDir, int action);

protected:
  void dragEnterEvent(QDragEnterEvent *e) override;
  void dragMoveEvent(QDragMoveEvent *e) override;
  void dragLeaveEvent(QDragLeaveEvent *e) override;
  void dropEvent(QDropEvent *e) override;

private:
  int placeRowAt(const QPoint &viewportPos) const; // строка-место (не заголовок) или -1
  void setDropRow(int row);

  bool collapsed_ = false;
  int dropRow_ = -1;
};