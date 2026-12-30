#include "ShortcutsPanel.hpp"
#include "Anim.hpp"
#include "CloseButton.hpp"
#include "Keymap.hpp"
#include "Theme.hpp"
#include <QHBoxLayout>
#include <QKeySequence>
#include <QLabel>
#include <QPushButton>
#include <QSettings>
#include <QVBoxLayout>
#include <algorithm>

ShortcutsPanel::ShortcutsPanel(QWidget *host) : QFrame(host), host_(host) {
  setObjectName(QStringLiteral("Overlay"));
  setFocusPolicy(Qt::StrongFocus);
  const int wantWidth = std::clamp(host->width() / 2, 400, 520);
  const QString dim = QStringLiteral("color:%1;background:transparent;").arg(mango::theme::textDim.name());
  const QString accent = QStringLiteral("color:%1;background:transparent;").arg(mango::theme::accent.name());

  auto *root = new QVBoxLayout(this);
  root->setContentsMargins(16, 12, 10, 14);
  root->setSpacing(6);

  auto *header = new QHBoxLayout;
  auto *names = new QVBoxLayout;
  names->setSpacing(1);
  auto *title = new QLabel(tr("Keyboard shortcuts"));
  QFont f = title->font();
  f.setBold(true);
  title->setFont(f);
  auto *sub = new QLabel(tr("The most useful ones. Every one of them can be changed in the config file."));
  sub->setWordWrap(true);
  sub->setStyleSheet(dim);
  names->addWidget(title);
  names->addWidget(sub);
  auto *closeBtn = new CloseButton;
  closeBtn->setFixedSize(24, 24);
  closeBtn->setFocusPolicy(Qt::NoFocus);
  connect(closeBtn, &QAbstractButton::clicked, this, &ShortcutsPanel::dismiss);
  header->addLayout(names, 1);
  header->addWidget(closeBtn, 0, Qt::AlignTop);
  root->addLayout(header);
  root->addSpacing(6);

  const auto heading = [this, root, dim](const QString &t) {
    auto *l = new QLabel(t.toUpper());
    QFont hf = l->font();
    hf.setBold(true);
    hf.setPixelSize(11);
    hf.setLetterSpacing(QFont::AbsoluteSpacing, 0.8);
    l->setFont(hf);
    l->setStyleSheet(dim);
    root->addSpacing(4);
    root->addWidget(l);
  };
  const auto row = [this, root, accent](const QString &name, const QString &keys) {
    auto *h = new QHBoxLayout;
    auto *n = new QLabel(name);
    auto *k = new QLabel(keys.isEmpty() ? tr("not assigned") : keys);
    k->setStyleSheet(accent);
    k->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
    h->addWidget(n, 1);
    h->addWidget(k);
    root->addLayout(h);
  };

  heading(tr("Everywhere"));
  const QList<QPair<QString, QString>> actions{
      {QStringLiteral("palette"), tr("Command palette")},
      {QStringLiteral("settings"), tr("Settings")},
      {QStringLiteral("toggleVim"), tr("Vim mode on / off")},
      {QStringLiteral("dual"), tr("Dual pane")},
      {QStringLiteral("sidebar"), tr("Sidebar")},
      {QStringLiteral("toggleGrid"), tr("List / grid view")},
      {QStringLiteral("refresh"), tr("Refresh folder")},
      {QStringLiteral("bookmark"), tr("Bookmark this folder")},
      {QStringLiteral("newTab"), tr("New tab")},
      {QStringLiteral("toggleTheme"), tr("Next theme")},
  };
  for (const auto &a : actions) {
    row(a.second, keymap::get(a.first).toString(QKeySequence::NativeText));
  }
  heading(tr("In the list"));
  row(tr("Search in the folder"), QStringLiteral("/  or  Ctrl+F"));
  row(tr("Rename"), QStringLiteral("F2"));
  row(tr("Copy / cut / paste"), QStringLiteral("Ctrl+C / Ctrl+X / Ctrl+V"));
  row(tr("Move to trash"), QStringLiteral("Del"));
  row(tr("Icon size"), tr("Ctrl + mouse wheel"));
  row(tr("Context menu (tags, archives, open with)"), tr("right click"));

  root->addSpacing(8);
  auto *buttons = new QHBoxLayout;
  hideBtn_ = new QPushButton;
  hideBtn_->setCheckable(true);
  hideBtn_->setFocusPolicy(Qt::NoFocus);
  hideBtn_->setStyleSheet(QStringLiteral("QPushButton{padding:4px 10px;}QPushButton:checked{border-color:%1;color:%1;}")
                              .arg(mango::theme::accent.name()));
  const auto sync = [this](bool on) {
    hideBtn_->setText(on ? QStringLiteral("✓ ") + tr("Don't show at startup") : tr("Don't show at startup"));
  };
  hideBtn_->setChecked(QSettings().value(QStringLiteral("ui/hideShortcuts"), false).toBool());
  sync(hideBtn_->isChecked());
  // the text with the tick is the longest one: keep room for it so the tick is never cut off
  hideBtn_->setMinimumWidth(hideBtn_->fontMetrics().horizontalAdvance(QStringLiteral("✓ ") + tr("Don't show at startup")) + 32);
  connect(hideBtn_, &QPushButton::toggled, this, sync);
  auto *settings = new QPushButton(tr("Settings"));
  settings->setFocusPolicy(Qt::NoFocus);
  auto *ok = new QPushButton(tr("Close"));
  ok->setObjectName(QStringLiteral("BannerAccept"));
  ok->setFocusPolicy(Qt::NoFocus);
  connect(settings, &QPushButton::clicked, this, [this] {
    emit settingsRequested();
    dismiss();
  });
  connect(ok, &QPushButton::clicked, this, &ShortcutsPanel::dismiss);
  buttons->addWidget(hideBtn_);
  buttons->addStretch(1);
  buttons->addWidget(settings);
  buttons->addWidget(ok);
  root->addLayout(buttons);

  host_->installEventFilter(this);
  layout()->activate();
  setFixedWidth(std::max(wantWidth, layout()->totalMinimumSize().width()));
  adjustSize();
  reposition();
  show();
  raise();
  mango::anim::appear(this);
  setFocus();
}

void ShortcutsPanel::dismiss() {
  if (property("dismissing").toBool()) {
    return; // the card is already fading out
  }
  setProperty("dismissing", true);
  QSettings().setValue(QStringLiteral("ui/hideShortcuts"), hideBtn_->isChecked());
  emit closed();
  mango::anim::disappear(this, [this] {
    hide();
    deleteLater();
  });
}

void ShortcutsPanel::reposition() {
  move(std::max(8, (host_->width() - width()) / 2), std::max(8, (host_->height() - height()) / 3));
}

bool ShortcutsPanel::eventFilter(QObject *o, QEvent *e) {
  if (o == host_ && e->type() == QEvent::Resize) {
    reposition();
  }
  return QFrame::eventFilter(o, e);
}

void ShortcutsPanel::keyPressEvent(QKeyEvent *e) {
  if (e->key() == Qt::Key_Escape || e->key() == Qt::Key_Return || e->key() == Qt::Key_Enter) {
    dismiss();
    return;
  }
  QFrame::keyPressEvent(e);
}
