#include "PasswordPanel.hpp"
#include "CloseButton.hpp"
#include "Theme.hpp"
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QVBoxLayout>
#include <algorithm>
#include "Anim.hpp"

PasswordPanel::PasswordPanel(int token, const QString &archiveName, bool wrong, QWidget *host)
    : QFrame(host), token_(token), host_(host) {
  setObjectName(QStringLiteral("Overlay"));
  setFocusPolicy(Qt::StrongFocus);
  setFixedWidth(std::clamp(host->width() / 3, 340, 420));

  auto *root = new QVBoxLayout(this);
  root->setContentsMargins(16, 12, 10, 14);
  root->setSpacing(10);

  auto *header = new QHBoxLayout;
  auto *names = new QVBoxLayout;
  names->setSpacing(1);
  auto *title = new QLabel(tr("Password required"));
  QFont f = title->font();
  f.setBold(true);
  title->setFont(f);
  auto *sub = new QLabel(archiveName);
  sub->setStyleSheet(QStringLiteral("color:%1;").arg(mango::theme::textDim.name()));
  names->addWidget(title);
  names->addWidget(sub);
  auto *closeBtn = new CloseButton;
  closeBtn->setFixedSize(24, 24);
  closeBtn->setFocusPolicy(Qt::NoFocus);
  connect(closeBtn, &QAbstractButton::clicked, this, &PasswordPanel::dismiss);
  header->addLayout(names, 1);
  header->addWidget(closeBtn, 0, Qt::AlignTop);
  root->addLayout(header);

  edit_ = new QLineEdit;
  edit_->setEchoMode(QLineEdit::Password);
  edit_->setPlaceholderText(tr("Password"));
  connect(edit_, &QLineEdit::returnPressed, this, &PasswordPanel::submit);
  root->addWidget(edit_);

  if (wrong) {
    auto *hint = new QLabel(tr("Wrong password, try again"));
    hint->setStyleSheet(QStringLiteral("color:#E06C75;"));
    root->addWidget(hint);
  }

  auto *buttons = new QHBoxLayout;
  buttons->addStretch(1);
  auto *cancel = new QPushButton(tr("Cancel"));
  cancel->setFocusPolicy(Qt::NoFocus);
  auto *ok = new QPushButton(tr("Extract"));
  ok->setObjectName(QStringLiteral("BannerAccept"));
  ok->setFocusPolicy(Qt::NoFocus);
  connect(cancel, &QPushButton::clicked, this, &PasswordPanel::dismiss);
  connect(ok, &QPushButton::clicked, this, &PasswordPanel::submit);
  buttons->addWidget(cancel);
  buttons->addWidget(ok);
  root->addLayout(buttons);

  host_->installEventFilter(this);
  layout()->activate();
  adjustSize();
  reposition();
  show();
  raise();
  mango::anim::appear(this);
  edit_->setFocus();
}

void PasswordPanel::submit() {
  if (edit_->text().isEmpty() || answered_) {
    return;
  }
  answered_ = true;
  const QString pw = edit_->text();
  edit_->clear();
  emit submitted(token_, pw);
  dismiss();
}

void PasswordPanel::dismiss() {
  if (property("dismissing").toBool()) {
    return; // the card is already fading out
  }
  setProperty("dismissing", true);
  if (!answered_) {
    answered_ = true;
    emit cancelled(token_);
  }
  edit_->clear();
  emit closed();
  mango::anim::disappear(this, [this] {
    hide();
    deleteLater();
  });
}

void PasswordPanel::reposition() {
  move(std::max(8, (host_->width() - width()) / 2), std::max(8, (host_->height() - height()) / 3));
}

bool PasswordPanel::eventFilter(QObject *o, QEvent *e) {
  if (o == host_ && e->type() == QEvent::Resize) {
    reposition();
  }
  return QFrame::eventFilter(o, e);
}

void PasswordPanel::keyPressEvent(QKeyEvent *e) {
  if (e->key() == Qt::Key_Escape) {
    dismiss();
    return;
  }
  QFrame::keyPressEvent(e);
}