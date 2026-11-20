#pragma once
#include <QFrame>
#include <functional>
#include <vector>

class QLabel;
class QPushButton;
class QShortcut;
class QTimer;

// Inline-баннер поверх окна (без модальных диалогов).
// ask(): подтверждение (Enter/Esc или кнопки). showInfo(): сообщение с таймаутом.
class Banner : public QFrame {
  Q_OBJECT
public:
  explicit Banner(QWidget *host, int bottomMargin = 40);
  void showInfo(const QString &text, int timeoutMs = 3500);
  void showBusy(const QString &text);
  void ask(const QString &text, const QString &acceptLabel, std::function<void()> onAccept);

protected:
  bool eventFilter(QObject *, QEvent *) override;

private:
  void present(const QString &text);
  void setAsking(bool on);
  void accept();
  void dismiss();
  void reposition();

  QLabel *label_;
  QPushButton *ok_;
  QPushButton *cancel_;
  QTimer *timer_;
  std::vector<QShortcut *> keys_; // активны только пока показан вопрос
  std::function<void()> onAccept_;
  int bottomMargin_;
};