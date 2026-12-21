#pragma once
#include <QStringList>
#include <QVector>
#include <QWidget>

class QCompleter;
class QFileSystemModel;
class QLineEdit;

class BreadcrumbBar : public QWidget {
  Q_OBJECT
public:
  explicit BreadcrumbBar(QWidget *parent = nullptr);
  void setPath(const QString &absPath);
  void startEdit(); // ввод пути вручную (Ctrl+L, клик по пустому месту)
  bool editing() const; // the path is being typed
  QSize sizeHint() const override;
signals:
  void pathActivated(const QString &absPath);
  void editFinished(); // ввод закончен: вернуть фокус в список
  void openInNewTabRequested(const QString &absPath);   // right click on a folder of the path
  void openInOtherPaneRequested(const QString &absPath);

protected:
  void paintEvent(QPaintEvent *) override;
  void mouseMoveEvent(QMouseEvent *) override;
  void mousePressEvent(QMouseEvent *) override;
  void leaveEvent(QEvent *) override;
  void resizeEvent(QResizeEvent *) override;
  bool eventFilter(QObject *, QEvent *) override;

private:
  struct Seg {
    QString label, path;
    QRect rect;
  };
  void ensureCompleter();
  void showSegmentMenu(const QString &path, const QPoint &global);
  void beginEdit(bool selectAll); // a click puts the cursor at the end, Ctrl+L selects the whole path
  void relayout();
  int hitTest(const QPoint &) const;
  void commitEdit();
  void cancelEdit();
  void markInvalid(bool bad);
  void cycleCompletion(int step); // Tab / Shift+Tab по вариантам
  QVector<Seg> segs_; // только видимые сегменты (хвост пути)
  QStringList labels_, paths_;
  QString current_;
  bool truncated_ = false;
  int hover_ = -1;
  QLineEdit *edit_;
  QCompleter *completer_;
  QFileSystemModel *fsModel_;
};