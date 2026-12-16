#include "TabbedPane.hpp"
#include "CloseButton.hpp"
#include "FileSystemPane.hpp"
#include "Theme.hpp"
#include <QFileInfo>
#include <QMouseEvent>
#include <QPainter>
#include <QPointer>
#include <QTabBar>
#include <QTabWidget>
#include <QTimer>
#include <QVBoxLayout>
#include <algorithm>
#include <functional>

namespace {
QString titleFor(const QString &path) {
  const QString n = QFileInfo(path).fileName();
  return n.isEmpty() ? QStringLiteral("/") : n;
}
constexpr int kMaxClosed = 10;

// These numbers must match the style sheet of the tabs below ("margin:0 4px 4px 0").
constexpr int kTabMarginRight = 4;
constexpr int kTabMarginBottom = 4;
constexpr int kCrossBox = 16;   // clickable square of the cross
constexpr int kCrossInset = 6;  // distance from the right edge of the tab

// Tab bar whose tabs all have the same width (the bar is divided equally, within 110..200 px) and which draws
// its own close crosses. A button widget would be centered in the whole tab rectangle, including the bottom
// margin of the style sheet, so it would sit lower than the visible tab; here the cross is centered in the tab.
class EqualTabBar : public QTabBar {
public:
  std::function<void(int)> closeRequested;

  explicit EqualTabBar(QWidget *parent = nullptr) : QTabBar(parent) { setMouseTracking(true); }

  // Zen mode: the bar grows from nothing to its full height (the tab widget lays itself out by the size hint).
  void setReveal(double t) {
    t = std::clamp(t, 0.0, 1.0);
    if (qFuzzyCompare(reveal_ + 1.0, t + 1.0)) {
      return;
    }
    reveal_ = t;
    updateGeometry();
    update();
  }
  QSize sizeHint() const override {
    QSize s = QTabBar::sizeHint();
    s.setHeight(qRound(s.height() * reveal_));
    return s;
  }
  QSize minimumSizeHint() const override {
    QSize s = QTabBar::minimumSizeHint();
    s.setHeight(qRound(s.height() * reveal_));
    return s;
  }

protected:
  QSize tabSizeHint(int index) const override {
    const QSize base = QTabBar::tabSizeHint(index);
    const int w = std::clamp(width() / std::max(1, count()), 110, 200);
    return {w, base.height()};
  }

  void paintEvent(QPaintEvent *e) override {
    QTabBar::paintEvent(e);
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    for (int i = 0; i < count(); ++i) {
      const bool hot = i == hover_;
      const QRect cr = closeRect(i);
      if (hot) {
        p.setPen(Qt::NoPen);
        p.setBrush(mango::theme::border);
        p.drawRoundedRect(cr, 4, 4);
      }
      QColor col = hot ? mango::theme::accent : mango::theme::text;
      if (!hot && i != currentIndex()) {
        col.setAlphaF(0.7); // background tabs are a bit quieter
      }
      mango::ui::paintCloseMark(&p, QRectF(cr).adjusted(4.5, 4.5, -4.5, -4.5), col);
    }
  }

  void mouseMoveEvent(QMouseEvent *e) override {
    const int h = closeAt(e->position().toPoint());
    if (h != hover_) {
      hover_ = h;
      update();
    }
    QTabBar::mouseMoveEvent(e);
  }

  void leaveEvent(QEvent *e) override {
    if (hover_ != -1) {
      hover_ = -1;
      update();
    }
    QTabBar::leaveEvent(e);
  }

  void mousePressEvent(QMouseEvent *e) override {
    if (e->button() == Qt::LeftButton) {
      const int i = closeAt(e->position().toPoint());
      if (i >= 0) {
        pressed_ = i; // no tab selection or drag when the cross is pressed
        e->accept();
        return;
      }
    }
    QTabBar::mousePressEvent(e);
  }

  void mouseReleaseEvent(QMouseEvent *e) override {
    if (pressed_ >= 0) {
      const int i = pressed_;
      pressed_ = -1;
      if (closeAt(e->position().toPoint()) == i && closeRequested) {
        closeRequested(i);
      }
      e->accept();
      return;
    }
    QTabBar::mouseReleaseEvent(e);
  }

private:
  // The visible tab is the tab rectangle without the style sheet margins; the cross is centered in it.
  QRect closeRect(int i) const {
    const QRect pill = tabRect(i).adjusted(0, 0, -kTabMarginRight, -kTabMarginBottom);
    return QRect(pill.right() - kCrossInset - kCrossBox + 1, pill.top() + (pill.height() - kCrossBox) / 2, kCrossBox,
                 kCrossBox);
  }
  int closeAt(const QPoint &pt) const {
    const int i = tabAt(pt);
    return (i >= 0 && closeRect(i).adjusted(-3, -3, 3, 3).contains(pt)) ? i : -1;
  }

  int hover_ = -1;
  int pressed_ = -1;
  double reveal_ = 1.0;
};

class EqualTabWidget : public QTabWidget {
public:
  EqualTabWidget() { setTabBar(new EqualTabBar); }
};
} // namespace

TabbedPane::TabbedPane(Wire wire, QWidget *parent) : QWidget(parent), wire_(std::move(wire)) {
  using namespace mango::theme;
  tabs_ = new EqualTabWidget;
  tabs_->setDocumentMode(true);
  tabs_->setMovable(true);            // tabs can be reordered by dragging
  tabs_->tabBar()->setAutoHide(true); // with a single tab the tab bar is hidden
  tabs_->tabBar()->setExpanding(false);
  tabs_->tabBar()->setElideMode(Qt::ElideMiddle);
  tabs_->tabBar()->setDrawBase(false);
  tabs_->tabBar()->installEventFilter(this); // the middle mouse button closes a tab
  // The right padding keeps the tab title away from the close cross.
  tabs_->setStyleSheet(QStringLiteral("QTabWidget::pane{border:none;top:0px;}"
                                      "QTabBar{background:transparent;}"
                                      "QTabBar::tab{background:%1;color:%2;padding:5px 26px 5px 12px;"
                                      "margin:0 4px 4px 0;border-radius:6px;}"
                                      "QTabBar::tab:selected{background:%3;color:%4;}"
                                      "QTabBar::tab:hover:!selected{background:%3;}")
                           .arg(surface.name(), textDim.name(), elevated.name(), text.name()));

  // Closing from the cross: deferred, because the tab bar is still handling the mouse event.
  static_cast<EqualTabBar *>(tabs_->tabBar())->closeRequested = [this](int i) {
    const QPointer<FileSystemPane> pane = paneAt(i);
    if (pane != nullptr) {
      QTimer::singleShot(0, this, [this, pane] {
        if (pane != nullptr) {
          closeTab(tabs_->indexOf(pane));
        }
      });
    }
  };

  auto *l = new QVBoxLayout(this);
  l->setContentsMargins(0, 0, 0, 0);
  l->addWidget(tabs_);

  connect(tabs_, &QTabWidget::currentChanged, this, [this](int i) {
    if (FileSystemPane *p = paneAt(i)) {
      emit currentPaneChanged(p);
      if (isVisible()) {
        p->focusView(); // the tab was switched: the keyboard goes straight to its list
      }
    }
  });
}

FileSystemPane *TabbedPane::paneAt(int index) const {
  return qobject_cast<FileSystemPane *>(tabs_->widget(index));
}

FileSystemPane *TabbedPane::current() const { return qobject_cast<FileSystemPane *>(tabs_->currentWidget()); }
int TabbedPane::count() const { return tabs_->count(); }
int TabbedPane::currentIndex() const { return tabs_->currentIndex(); }

QList<FileSystemPane *> TabbedPane::panes() const {
  QList<FileSystemPane *> out;
  for (int i = 0; i < tabs_->count(); ++i) {
    if (FileSystemPane *p = paneAt(i)) {
      out << p;
    }
  }
  return out;
}

FileSystemPane *TabbedPane::addTab(const QString &path) {
  auto *p = new FileSystemPane;
  if (!path.isEmpty()) {
    p->setPath(path);
  }
  wire_(p); // the window connects its signals before the tab becomes current
  const int idx = tabs_->addTab(p, titleFor(p->path()));
  tabs_->setTabToolTip(idx, p->path());

  connect(p, &FileSystemPane::pathChanged, this, [this, p](const QString &dir) {
    const int i = tabs_->indexOf(p);
    if (i >= 0) {
      tabs_->setTabText(i, titleFor(dir));
      tabs_->setTabToolTip(i, dir);
    }
  });
  tabs_->setCurrentIndex(idx);
  return p;
}

bool TabbedPane::closeTab(int index) {
  if (tabs_->count() <= 1 || index < 0 || index >= tabs_->count()) {
    return false; // the last tab is never closed
  }
  FileSystemPane *p = paneAt(index);
  closed_.prepend(p->path());
  while (closed_.size() > kMaxClosed) {
    closed_.removeLast();
  }
  emit paneRemoved(p);
  tabs_->removeTab(index); // currentChanged arrives if the current tab changes
  p->releaseLater(); // not deleteLater(): see FileSystemPane::releaseLater
  return true;
}

bool TabbedPane::reopenClosed() {
  while (!closed_.isEmpty()) {
    const QString path = closed_.takeFirst();
    if (QFileInfo(path).isDir()) {
      addTab(path);
      return true;
    }
  }
  return false;
}

void TabbedPane::selectTab(int index) {
  if (index >= 0 && index < tabs_->count()) {
    tabs_->setCurrentIndex(index);
  }
}

void TabbedPane::cycle(int step) {
  const int n = tabs_->count();
  if (n > 1) {
    tabs_->setCurrentIndex(((tabs_->currentIndex() + step) % n + n) % n);
  }
}

bool TabbedPane::eventFilter(QObject *o, QEvent *e) {
  if (o == tabs_->tabBar() && e->type() == QEvent::MouseButtonRelease) {
    auto *me = static_cast<QMouseEvent *>(e);
    if (me->button() == Qt::MiddleButton) {
      const int i = tabs_->tabBar()->tabAt(me->position().toPoint());
      if (i >= 0) {
        closeTab(i);
        return true;
      }
    }
  }
  return QWidget::eventFilter(o, e);
}

void TabbedPane::setBarHidden(bool hidden) {
  if (barHidden_ == hidden) {
    return;
  }
  barHidden_ = hidden;
  auto *bar = static_cast<EqualTabBar *>(tabs_->tabBar());
  tabs_->tabBar()->setAutoHide(!hidden); // hidden: shown and hidden by hand; otherwise: only with several tabs
  if (hidden) {
    tabs_->tabBar()->hide();
  } else {
    bar->setReveal(1.0);
    tabs_->tabBar()->setVisible(tabs_->count() > 1);
  }
}

void TabbedPane::peekBar(bool show) {
  if (barHidden_) {
    tabs_->tabBar()->setVisible(show && tabs_->count() > 1);
  }
}

void TabbedPane::setBarReveal(double t) {
  if (!barHidden_) {
    return;
  }
  static_cast<EqualTabBar *>(tabs_->tabBar())->setReveal(t);
  tabs_->tabBar()->setVisible(t > 0.0 && tabs_->count() > 1);
}
