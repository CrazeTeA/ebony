#pragma once
#include "FsUtil.hpp"
#include "Icons.hpp"
#include <QFrame>
#include <QFutureWatcher>
#include <QStringList>
#include <atomic>
#include <memory>

class QGridLayout;
class QLabel;

// An icon painted live: it follows the theme when the theme changes while the card is open.
class KindIcon : public QWidget {
public:
    explicit KindIcon(QWidget *parent = nullptr);
    void setKind(mango::icons::Kind k) {
        kind_ = k;
        update();
    }

protected:
    void paintEvent(QPaintEvent *) override;

private:
    mango::icons::Kind kind_ = mango::icons::Kind::File;
};

// "Properties" of a file, a folder or a selection: a compact card over the window (no separate window).
// Folder sizes are computed in the background. Closed by the cross or Esc.
class InfoPanel : public QFrame {
    Q_OBJECT
  public:
    InfoPanel(const QStringList &paths, QWidget *host);
    ~InfoPanel() override;

    signals:
      void closed();

protected:
    bool eventFilter(QObject *o, QEvent *e) override;
    void keyPressEvent(QKeyEvent *e) override;

private:
    QLabel *addRow(const QString &caption, const QString &value, const QString &tip = QString());
    QString fit(const QString &s) const; // elided to the width of the value column
    void setHeader(const QString &title, mango::icons::Kind kind);
    void buildSingle(const QString &path);
    void buildMulti(const QStringList &paths);
    void startTotals(const QStringList &paths);
    void dismiss();
    void reposition();

    QWidget *host_;
    KindIcon *icon_ = nullptr;
    QLabel *title_ = nullptr;
    QLabel *subtitle_ = nullptr;
    QGridLayout *grid_ = nullptr;
    int row_ = 0;
    bool single_ = false;
    bool dismissed_ = false;
    QString base_; // the part of the subtitle that does not depend on the size
    QLabel *containsValue_ = nullptr;
    QFutureWatcher<mango::fsutil::Totals> watcher_;
    std::shared_ptr<std::atomic<bool>> cancel_;
};