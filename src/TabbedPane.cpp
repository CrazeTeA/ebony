#include "TabbedPane.hpp"
#include "FileSystemPane.hpp"
#include "Theme.hpp"
#include <QFileInfo>
#include <QMouseEvent>
#include <QTabBar>
#include <QTabWidget>
#include <QToolButton>
#include <QVBoxLayout>
#include <algorithm>

namespace {
QString titleFor(const QString &path) {
  const QString n = QFileInfo(path).fileName();
  return n.isEmpty() ? QStringLiteral("/") : n;
}
constexpr int kMaxClosed = 10;

// Tab bar whose tabs all have the same width: the bar is divided equally, within 110..200 px.
class EqualTabBar : public QTabBar {
public:
  using QTabBar::QTabBar;

protected:
  QSize tabSizeHint(int index) const override {
    const QSize base = QTabBar::tabSizeHint(index);
    const int w = std::clamp(width() / std::max(1, count()), 110, 200);
    return {w, base.height()};
  }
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
  tabs_->setStyleSheet(QStringLiteral("QTabWidget::pane{border:none;top:0px;}"
                                      "QTabBar{background:transparent;}"
                                      "QTabBar::tab{background:%1;color:%2;padding:5px 4px 5px 12px;"
                                      "margin:0 4px 4px 0;border-radius:6px;}"
                                      "QTabBar::tab:selected{background:%3;color:%4;}"
                                      "QTabBar::tab:hover:!selected{background:%3;}")
                           .arg(surface.name(), textDim.name(), elevated.name(), text.name()));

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

  // Own close button "×": the standard icon is invisible in a dark theme.
  auto *btn = new QToolButton;
  btn->setText(QStringLiteral("×"));
  btn->setAutoRaise(true);
  btn->setFocusPolicy(Qt::NoFocus);
  btn->setStyleSheet(QStringLiteral("QToolButton{border:none;color:%1;padding:0 4px;background:transparent;}"
                                    "QToolButton:hover{color:%2;}")
                         .arg(mango::theme::textDim.name(), mango::theme::accent.name()));
  connect(btn, &QToolButton::clicked, this, [this, p] { closeTab(tabs_->indexOf(p)); });
  tabs_->tabBar()->setTabButton(idx, QTabBar::RightSide, btn);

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
  p->deleteLater();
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