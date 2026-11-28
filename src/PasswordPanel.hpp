#pragma once
#include <QFrame>

class QLineEdit;

// Card over the window: asks for the password of an encrypted archive. The answer goes out by a signal;
// closing the card in any other way means "cancel".
class PasswordPanel : public QFrame {
    Q_OBJECT
  public:
    PasswordPanel(int token, const QString &archiveName, bool wrong, QWidget *host);

    signals:
      void submitted(int token, const QString &password);
    void cancelled(int token);
    void closed();

protected:
    bool eventFilter(QObject *o, QEvent *e) override;
    void keyPressEvent(QKeyEvent *e) override;

private:
    void submit();
    void dismiss();
    void reposition();

    int token_;
    QWidget *host_;
    QLineEdit *edit_ = nullptr;
    bool answered_ = false;
};