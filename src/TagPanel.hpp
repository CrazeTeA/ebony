#pragma once
#include <QColor>
#include <QFrame>
#include <QKeyEvent>
#include <QList>

class QLabel;
class QLineEdit;
class QPushButton;

// A card to make a tag or to change its colour: a name and one colour of the palette.
class TagPanel : public QFrame {
  Q_OBJECT
public:
  // name empty = a new tag; otherwise the colour of that tag is changed and the name stays as it is.
  TagPanel(QWidget *host, const QString &name, const QColor &current);

signals:
  void accepted(const QString &name, const QColor &color);
  void closed();

protected:
  bool eventFilter(QObject *o, QEvent *e) override;
  void keyPressEvent(QKeyEvent *e) override;

private:
  void submit();
  void dismiss();
  void reposition();
  void validate();

  QWidget *host_;
  QString name_;
  bool fixedName_;
  QLineEdit *edit_ = nullptr;
  QLabel *hint_ = nullptr;
  QPushButton *ok_ = nullptr;
  QList<QPushButton *> swatches_;
  bool done_ = false;
};
