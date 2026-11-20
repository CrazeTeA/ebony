#pragma once
#include <QFrame>
#include <QFutureWatcher>
#include <QImage>
#include <QList>
#include <QPixmap>
#include <QPoint>
#include <QPointF>
#include <QSize>
#include <QString>
#include <QWidget>

class QHideEvent;
class QLabel;
class QListWidget;
class QMovie;
class QPlainTextEdit;
class QShowEvent;
class QStackedWidget;
class QTimer;
class SyntaxHighlighter;

struct PreviewEntry {
  QString name;
  bool dir = false;
  qint64 size = -1;
};

// Результат фоновой подготовки превью (строится в пуле потоков).
struct PreviewResult {
  enum class Type { Empty, Text, Image, Folder, Message };
  Type type = Type::Empty;
  QString text;
  QString caption;
  QString path;     // файл-источник: по нему выбирается язык подсветки (тип Text)
  QImage image;
  QSize origSize;   // исходный размер картинки (для процентов масштаба)
  QString animPath; // не пусто = анимация (GIF/WebP/APNG): image — первый кадр, дальше играет QMovie
  QList<PreviewEntry> entries; // содержимое папки или архива
};

// Просмотрщик изображения: колесо = зум вокруг курсора, перетаскивание = панорама,
// двойной клик = «по размеру» <-> увеличение.
class ImageView : public QWidget {
  Q_OBJECT
public:
  explicit ImageView(QWidget *parent = nullptr);
  void setImage(const QPixmap &pix, const QSize &logicalSize);
  void setFrame(const QPixmap &pix); // следующий кадр анимации: зум и позиция сохраняются
  void zoomIn();
  void zoomOut();
  void zoomFit();

signals:
  void zoomChanged(int percent, bool fit);

protected:
  void paintEvent(QPaintEvent *) override;
  void wheelEvent(QWheelEvent *) override;
  void mousePressEvent(QMouseEvent *) override;
  void mouseMoveEvent(QMouseEvent *) override;
  void mouseReleaseEvent(QMouseEvent *) override;
  void mouseDoubleClickEvent(QMouseEvent *) override;
  void resizeEvent(QResizeEvent *) override;
  void keyPressEvent(QKeyEvent *) override;

private:
  double fitScale() const;
  void applyFit();
  void clampOffset();
  void zoomAt(const QPointF &anchor, double factor);
  void emitZoom();

  QPixmap pix_;
  QSize logical_;
  double scale_ = 1.0;
  bool fit_ = true;
  QPointF offset_;
  QPointF dragOffset_;
  QPoint dragStart_;
  bool dragging_ = false;
};

class PreviewPanel : public QFrame {
  Q_OBJECT
public:
  explicit PreviewPanel(QWidget *parent = nullptr);
  void showPath(const QString &path); // с дебаунсом: стрелки не плодят задачи
  void zoomIn();
  void zoomOut();
  void zoomFit();

protected:
  void hideEvent(QHideEvent *) override;
  void showEvent(QShowEvent *) override;

private:
  void apply(const PreviewResult &r);
  void startMovie(const QString &path);
  void stopMovie();
  bool imageShown() const;

  QStackedWidget *stack_;
  QLabel *message_;
  QPlainTextEdit *text_;
  SyntaxHighlighter *hl_ = nullptr;
  ImageView *imageView_;
  QListWidget *folder_;
  QLabel *caption_;
  QTimer *debounce_;
  QMovie *movie_ = nullptr;
  QFutureWatcher<PreviewResult> watcher_;
  QString currentPath_;
  QString pendingPath_;
  QString baseCaption_;
};