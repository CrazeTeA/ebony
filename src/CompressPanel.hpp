#pragma once
#include <QFrame>
#include <QStringList>

class QButtonGroup;
class QLabel;
class QLineEdit;
class QSlider;

// "Compress" card over the window: name, format, level and an optional password (zip, 7z).
// Closed by the cross, Esc or the buttons.
class CompressPanel : public QFrame {
    Q_OBJECT
  public:
    CompressPanel(const QStringList &paths, QWidget *host);

    signals:
      void requested(const QString &stem, const QString &formatId, int level, const QString &password);
    void closed();

protected:
    bool eventFilter(QObject *o, QEvent *e) override;
    void keyPressEvent(QKeyEvent *e) override;

private:
    void selectFormat(const QString &id);
    void updateLevelText();
    void submit();
    void dismiss();
    void reposition();

    QWidget *host_;
    QString defaultStem_;
    QString formatId_;
    QLineEdit *name_ = nullptr;
    QLabel *ext_ = nullptr;
    QWidget *levelRow_ = nullptr;
    QSlider *level_ = nullptr;
    QLabel *levelText_ = nullptr;
    QWidget *passRow_ = nullptr;
    QLineEdit *pass_ = nullptr;
    QLineEdit *pass2_ = nullptr;
    QButtonGroup *group_ = nullptr;
    bool dismissed_ = false;
};