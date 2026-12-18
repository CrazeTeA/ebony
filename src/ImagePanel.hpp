#pragma once
#include <QFrame>
#include <QStringList>

class QButtonGroup;
class QLabel;
class QPushButton;
class QSlider;

// "Convert images" card over the window: the format and, for lossy formats, the quality.
// Keys: Left / Right the format, Up / Down the quality, Enter converts, Esc closes.
class ImagePanel : public QFrame {
  Q_OBJECT
public:
  ImagePanel(const QStringList &paths, QWidget *host);

signals:
  void requested(const QString &formatId, int quality, bool keepMeta);
  void closed();

protected:
  bool eventFilter(QObject *o, QEvent *e) override;
  void keyPressEvent(QKeyEvent *e) override;

private:
  void selectFormat(const QString &id);
  void stepFormat(int d);
  void updateQualityText();
  void submit();
  void dismiss();
  void reposition();

  QWidget *host_;
  QString formatId_;
  QWidget *qualityRow_ = nullptr;
  QSlider *quality_ = nullptr;
  QPushButton *meta_ = nullptr; // keep the data of the photo (only if exiftool is installed)
  QLabel *qualityText_ = nullptr;
  QButtonGroup *group_ = nullptr;
  bool dismissed_ = false;
};
