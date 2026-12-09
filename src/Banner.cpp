#include "Banner.hpp"
#include <QEvent>
#include <QHBoxLayout>
#include <QLabel>
#include <QPushButton>
#include <QShortcut>
#include <QTimer>
#include <algorithm>
#include "Anim.hpp"

Banner::Banner(QWidget *host, int bottomMargin) : QFrame(host), bottomMargin_(bottomMargin) {
  setObjectName(QStringLiteral("Overlay"));
  label_ = new QLabel;
  label_->setWordWrap(true);
  label_->setTextFormat(Qt::PlainText);
  cancel_ = new QPushButton(tr("Cancel (Esc)"));
  ok_ = new QPushButton;
  ok_->setObjectName(QStringLiteral("BannerAccept"));
  cancel_->setFocusPolicy(Qt::NoFocus); // фокус остаётся в списке файлов
  ok_->setFocusPolicy(Qt::NoFocus);

  auto *l = new QHBoxLayout(this);
  l->setContentsMargins(12, 8, 8, 8);
  l->setSpacing(8);
  l->addWidget(label_, 1);
  l->addWidget(cancel_);
  l->addWidget(ok_);

  timer_ = new QTimer(this);
  timer_->setSingleShot(true);
  connect(timer_, &QTimer::timeout, this, &Banner::dismiss);
  connect(cancel_, &QPushButton::clicked, this, &Banner::dismiss);
  connect(ok_, &QPushButton::clicked, this, &Banner::accept);

  const auto bind = [this](Qt::Key key, void (Banner::*fn)()) {
    auto *s = new QShortcut(QKeySequence(key), this);
    s->setContext(Qt::ApplicationShortcut);
    s->setEnabled(false);
    connect(s, &QShortcut::activated, this, fn);
    keys_.push_back(s);
  };
  bind(Qt::Key_Return, &Banner::accept);
  bind(Qt::Key_Enter, &Banner::accept);
  bind(Qt::Key_Escape, &Banner::dismiss);

  host->installEventFilter(this); // перепозиционирование при ресайзе окна
  hide();
}

void Banner::setAsking(bool on) {
  cancel_->setVisible(on);
  ok_->setVisible(on);
  for (QShortcut *s : keys_) {
    s->setEnabled(on);
  }
}

void Banner::present(const QString &text) {
  const bool wasHidden = not isVisible();
  mango::anim::cancel(this); // a fade-out that is still running
  label_->setText(text);
  reposition();
  show();
  raise();
  if (wasHidden) {
    mango::anim::appear(this);
  }
}

void Banner::showInfo(const QString &text, int timeoutMs) {
  onAccept_ = nullptr;
  setAsking(false);
  present(text);
  timer_->start(timeoutMs);
}

void Banner::showBusy(const QString &text) {
  onAccept_ = nullptr;
  timer_->stop();
  setAsking(false);
  present(text);
}

void Banner::ask(const QString &text, const QString &acceptLabel, std::function<void()> onAccept) {
  timer_->stop();
  onAccept_ = std::move(onAccept);
  ok_->setText(acceptLabel + tr(" (Enter)"));
  setAsking(true);
  present(text);
}

void Banner::accept() {
  auto fn = std::move(onAccept_);
  dismiss();
  if (fn) {
    fn();
  }
}

void Banner::dismiss() {
  timer_->stop();
  onAccept_ = nullptr;
  setAsking(false);
  mango::anim::disappear(this, [this] { hide(); });
}

void Banner::reposition() {
  QWidget *h = parentWidget();
  const int w = std::clamp(h->width() - 32, 280, 640);
  setFixedWidth(w);
  layout()->activate();
  adjustSize();
  move((h->width() - width()) / 2, h->height() - height() - bottomMargin_);
}

bool Banner::eventFilter(QObject *o, QEvent *e) {
  if (o == parentWidget() && e->type() == QEvent::Resize && isVisible()) {
    reposition();
  }
  return QFrame::eventFilter(o, e);
}