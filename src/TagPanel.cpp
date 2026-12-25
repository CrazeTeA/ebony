#include "TagPanel.hpp"
#include "Anim.hpp"
#include "CloseButton.hpp"
#include "Tags.hpp"
#include "Theme.hpp"
#include <QButtonGroup>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QSet>
#include <QVBoxLayout>
#include <algorithm>

namespace {
const QColor kPalette[] = {QColor(0xE0, 0x6C, 0x75), QColor(0xD1, 0x9A, 0x66), QColor(0xE5, 0xC0, 0x7B),
                           QColor(0x98, 0xC3, 0x79), QColor(0x56, 0xB6, 0xC2), QColor(0x61, 0xAF, 0xEF),
                           QColor(0xC6, 0x78, 0xDD), QColor(0xA0, 0xA8, 0xB0)};
constexpr int kColors = static_cast<int>(sizeof(kPalette) / sizeof(kPalette[0]));
} // namespace

TagPanel::TagPanel(QWidget *host, const QString &name, const QColor &current)
    : QFrame(host), host_(host), name_(name), fixedName_(!name.isEmpty()) {
  setObjectName(QStringLiteral("Overlay"));
  setFocusPolicy(Qt::StrongFocus);
  setFixedWidth(std::clamp(host->width() / 3, 340, 420));

  auto *root = new QVBoxLayout(this);
  root->setContentsMargins(16, 12, 10, 14);
  root->setSpacing(10);

  auto *header = new QHBoxLayout;
  auto *names = new QVBoxLayout;
  names->setSpacing(1);
  auto *title = new QLabel(fixedName_ ? tr("Colour of \"%1\"").arg(name) : tr("New tag"));
  QFont f = title->font();
  f.setBold(true);
  title->setFont(f);
  auto *sub = new QLabel(fixedName_ ? tr("Pick a colour") : tr("Pick a name and a colour"));
  sub->setStyleSheet(QStringLiteral("color:%1;").arg(mango::theme::textDim.name()));
  names->addWidget(title);
  names->addWidget(sub);
  auto *closeBtn = new CloseButton;
  closeBtn->setFixedSize(24, 24);
  closeBtn->setFocusPolicy(Qt::NoFocus);
  connect(closeBtn, &QAbstractButton::clicked, this, &TagPanel::dismiss);
  header->addLayout(names, 1);
  header->addWidget(closeBtn, 0, Qt::AlignTop);
  root->addLayout(header);

  edit_ = new QLineEdit;
  edit_->setPlaceholderText(tr("Tag name"));
  edit_->setVisible(!fixedName_);
  connect(edit_, &QLineEdit::textChanged, this, &TagPanel::validate);
  connect(edit_, &QLineEdit::returnPressed, this, &TagPanel::submit);
  root->addWidget(edit_);

  hint_ = new QLabel;
  hint_->setStyleSheet(QStringLiteral("color:#E06C75;"));
  hint_->hide();
  root->addWidget(hint_);

  // The colour a new tag gets by default: the first one of the palette that no tag has yet.
  QSet<QRgb> used;
  for (const QString &t : mango::tags::known()) {
    used.insert(mango::tags::color(t).rgb());
  }
  int preset = 0;
  if (current.isValid()) {
    for (int i = 0; i < kColors; ++i) {
      if (kPalette[i].rgb() == current.rgb()) {
        preset = i;
      }
    }
  } else {
    preset = static_cast<int>(mango::tags::known().size() % kColors);
    for (int i = 0; i < kColors; ++i) {
      if (!used.contains(kPalette[i].rgb())) {
        preset = i;
        break;
      }
    }
  }

  auto *group = new QButtonGroup(this);
  group->setExclusive(true);
  auto *row = new QHBoxLayout;
  row->setSpacing(8);
  for (int i = 0; i < kColors; ++i) {
    auto *b = new QPushButton;
    b->setCheckable(true);
    b->setFixedSize(26, 26);
    b->setFocusPolicy(Qt::NoFocus);
    b->setCursor(Qt::PointingHandCursor);
    b->setProperty("tagColor", kPalette[i].name());
    b->setStyleSheet(QStringLiteral("QPushButton{background:%1;border:2px solid transparent;border-radius:13px;padding:0;}"
                                    "QPushButton:hover,QPushButton:checked{border-color:%2;}")
                         .arg(kPalette[i].name(), mango::theme::text.name()));
    group->addButton(b);
    swatches_ << b;
    row->addWidget(b);
  }
  row->addStretch(1);
  root->addLayout(row);
  swatches_[preset]->setChecked(true);

  auto *buttons = new QHBoxLayout;
  buttons->addStretch(1);
  auto *cancel = new QPushButton(tr("Cancel"));
  cancel->setFocusPolicy(Qt::NoFocus);
  ok_ = new QPushButton(fixedName_ ? tr("Apply") : tr("Create"));
  ok_->setObjectName(QStringLiteral("BannerAccept"));
  ok_->setFocusPolicy(Qt::NoFocus);
  connect(cancel, &QPushButton::clicked, this, &TagPanel::dismiss);
  connect(ok_, &QPushButton::clicked, this, &TagPanel::submit);
  buttons->addWidget(cancel);
  buttons->addWidget(ok_);
  root->addLayout(buttons);
  validate();

  host_->installEventFilter(this);
  layout()->activate();
  adjustSize();
  reposition();
  show();
  raise();
  mango::anim::appear(this);
  if (fixedName_) {
    setFocus();
  } else {
    edit_->setFocus();
  }
}

void TagPanel::validate() {
  if (fixedName_) {
    ok_->setEnabled(true);
    return;
  }
  const QString n = mango::tags::cleanName(edit_->text());
  bool dup = false;
  for (const QString &t : mango::tags::known()) {
    if (t.compare(n, Qt::CaseInsensitive) == 0) {
      dup = true;
    }
  }
  hint_->setText(tr("A tag with this name already exists"));
  hint_->setVisible(dup);
  ok_->setEnabled(!n.isEmpty() && !dup);
  layout()->activate();
  adjustSize();
}

void TagPanel::submit() {
  if (done_ || !ok_->isEnabled()) {
    return;
  }
  QColor c = kPalette[0];
  for (QPushButton *b : std::as_const(swatches_)) {
    if (b->isChecked()) {
      c = QColor(b->property("tagColor").toString());
    }
  }
  const QString n = fixedName_ ? name_ : mango::tags::cleanName(edit_->text());
  if (n.isEmpty()) {
    return;
  }
  done_ = true;
  emit accepted(n, c);
  dismiss();
}

void TagPanel::dismiss() {
  if (property("dismissing").toBool()) {
    return; // the card is already fading out
  }
  setProperty("dismissing", true);
  emit closed();
  mango::anim::disappear(this, [this] {
    hide();
    deleteLater();
  });
}

void TagPanel::reposition() {
  move(std::max(8, (host_->width() - width()) / 2), std::max(8, (host_->height() - height()) / 3));
}

bool TagPanel::eventFilter(QObject *o, QEvent *e) {
  if (o == host_ && e->type() == QEvent::Resize) {
    reposition();
  }
  return QFrame::eventFilter(o, e);
}

void TagPanel::keyPressEvent(QKeyEvent *e) {
  if (e->key() == Qt::Key_Escape) {
    dismiss();
    return;
  }
  if (e->key() == Qt::Key_Return || e->key() == Qt::Key_Enter) {
    submit();
    return;
  }
  QFrame::keyPressEvent(e);
}
