#pragma once
#include <QFrame>
#include <QKeyEvent>

class QPushButton;

// A card with the most useful key bindings: shown on the first launches, opened again from the status bar.
class ShortcutsPanel : public QFrame {
  Q_OBJECT
public:
  explicit ShortcutsPanel(QWidget *host);

signals:
  void settingsRequested();
  void closed();

protected:
  bool eventFilter(QObject *o, QEvent *e) override;
  void keyPressEvent(QKeyEvent *e) override;

private:
  void dismiss();
  void reposition();

  QWidget *host_;
  QPushButton *hideBtn_ = nullptr;
};
