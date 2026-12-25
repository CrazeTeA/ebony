#pragma once
#include "Icons.hpp"
#include <QListWidget>

class Sidebar : public QListWidget {
  Q_OBJECT
public:
  explicit Sidebar(QWidget *parent = nullptr);
  void addSection(const QString &title);
  void addPlace(const QString &label, const QString &path, mango::icons::Kind kind);
  void addTag(const QString &name, const QColor &color); // a place of tag:<name> with a colored dot
  static constexpr int kDotRole = Qt::UserRole + 50;
  void setCollapsed(bool on); // режим одних иконок
  bool collapsed() const { return collapsed_; }
  void setCurrentPath(const QString &path);
  void focusSidebar();// подсветить место, если путь совпал
  void setVimMode(bool on) { vimMode_ = on; } // h/j/k/l, g, G only while it is on
  int dropRow() const { return dropRow_; }  // строка под курсором при перетаскивании файлов (для подсветки)

  signals:
  void pathRequested(const QString &path);
  void escapeRequested();
  // Файлы сброшены на место/закладку/диск. action — Qt::DropAction (Copy / Move / Link).
  void filesDropped(const QStringList &paths, const QString &destDir, int action);

protected:
  void keyPressEvent(QKeyEvent *e) override;
  void focusInEvent(QFocusEvent *e) override;
  void focusOutEvent(QFocusEvent *e) override;
  void dragEnterEvent(QDragEnterEvent *e) override;
  void dragMoveEvent(QDragMoveEvent *e) override;
  void dragLeaveEvent(QDragLeaveEvent *e) override;
  void dropEvent(QDropEvent *e) override;

private:
  int nextPlaceRow(int from, int step) const;
  int placeRowAt(const QPoint &viewportPos) const;
  void setDropRow(int row);
  bool vimMode_ = false;

  bool collapsed_ = false;
  int dropRow_ = -1;
};