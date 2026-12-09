#include "CompressPanel.hpp"
#include "Archive.hpp"
#include "CloseButton.hpp"
#include "Theme.hpp"
#include <QButtonGroup>
#include <QFileInfo>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QSettings>
#include <QSlider>
#include <QVBoxLayout>
#include <algorithm>
#include "Anim.hpp"

CompressPanel::CompressPanel(const QStringList &paths, QWidget *host) : QFrame(host), host_(host) {
  setObjectName(QStringLiteral("Overlay"));
  setFocusPolicy(Qt::StrongFocus);
  setFixedWidth(std::clamp(host->width() / 3, 360, 440));
  defaultStem_ = mango::archive::defaultStem(paths);

  auto *root = new QVBoxLayout(this);
  root->setContentsMargins(16, 12, 10, 14);
  root->setSpacing(10);

  // Header: title, what is compressed, the close cross.
  auto *header = new QHBoxLayout;
  auto *names = new QVBoxLayout;
  names->setSpacing(1);
  auto *title = new QLabel(tr("Compress"));
  QFont f = title->font();
  f.setBold(true);
  title->setFont(f);
  auto *sub = new QLabel(paths.size() == 1 ? QFileInfo(paths.first()).fileName() : tr("%1 items").arg(paths.size()));
  sub->setStyleSheet(QStringLiteral("color:%1;").arg(mango::theme::textDim.name()));
  names->addWidget(title);
  names->addWidget(sub);
  auto *closeBtn = new CloseButton;
  closeBtn->setFixedSize(24, 24);
  closeBtn->setFocusPolicy(Qt::NoFocus);
  connect(closeBtn, &QAbstractButton::clicked, this, &CompressPanel::dismiss);
  header->addLayout(names, 1);
  header->addWidget(closeBtn, 0, Qt::AlignTop);
  root->addLayout(header);

  auto *line = new QFrame;
  line->setFixedHeight(1);
  line->setStyleSheet(QStringLiteral("background:%1;").arg(mango::theme::border.name()));
  root->addWidget(line);

  // Name + extension.
  auto *nameRow = new QHBoxLayout;
  name_ = new QLineEdit(defaultStem_);
  ext_ = new QLabel;
  ext_->setStyleSheet(QStringLiteral("color:%1;").arg(mango::theme::textDim.name()));
  connect(name_, &QLineEdit::returnPressed, this, &CompressPanel::submit);
  nameRow->addWidget(name_, 1);
  nameRow->addWidget(ext_);
  root->addLayout(nameRow);

  // Formats: chips in a grid (only the formats whose tools are installed).
  auto *chips = new QGridLayout;
  chips->setSpacing(6);
  group_ = new QButtonGroup(this);
  group_->setExclusive(true);
  const QString chipStyle = QStringLiteral("QPushButton{padding:4px 10px;}QPushButton:checked{border-color:%1;color:%1;}")
                                .arg(mango::theme::accent.name());
  const auto &fmts = mango::archive::formats();
  for (int i = 0; i < fmts.size(); ++i) {
    auto *b = new QPushButton(fmts[i].label);
    b->setCheckable(true);
    b->setFocusPolicy(Qt::NoFocus);
    b->setStyleSheet(chipStyle);
    group_->addButton(b);
    chips->addWidget(b, i / 4, i % 4);
    const QString id = fmts[i].id;
    connect(b, &QPushButton::clicked, this, [this, id] { selectFormat(id); });
  }
  root->addLayout(chips);

  // Level (hidden for formats without one).
  levelRow_ = new QWidget;
  levelRow_->setStyleSheet(QStringLiteral("background:transparent;"));
  auto *lr = new QHBoxLayout(levelRow_);
  lr->setContentsMargins(0, 0, 0, 0);
  auto *cap = new QLabel(tr("Level"));
  cap->setStyleSheet(QStringLiteral("color:%1;").arg(mango::theme::textDim.name()));
  level_ = new QSlider(Qt::Horizontal);
  level_->setFocusPolicy(Qt::NoFocus);
  levelText_ = new QLabel;
  levelText_->setMinimumWidth(120);
  connect(level_, &QSlider::valueChanged, this, [this] { updateLevelText(); });
  lr->addWidget(cap);
  lr->addWidget(level_, 1);
  lr->addWidget(levelText_);
  root->addWidget(levelRow_);

  // Password (zip and 7z): the archive is encrypted with AES-256. The second field protects from a typo.
  passRow_ = new QWidget;
  passRow_->setStyleSheet(QStringLiteral("background:transparent;"));
  auto *pl = new QVBoxLayout(passRow_);
  pl->setContentsMargins(0, 0, 0, 0);
  pl->setSpacing(6);
  pass_ = new QLineEdit;
  pass_->setEchoMode(QLineEdit::Password);
  pass_->setPlaceholderText(tr("Password (optional)"));
  pass2_ = new QLineEdit;
  pass2_->setEchoMode(QLineEdit::Password);
  pass2_->setPlaceholderText(tr("Repeat password"));
  pass2_->hide();
  connect(pass_, &QLineEdit::textChanged, this, [this](const QString &t) {
    pass2_->setVisible(!t.isEmpty());
    layout()->activate();
    adjustSize();
    reposition();
  });
  connect(pass2_, &QLineEdit::textChanged, this, [this] { pass2_->setStyleSheet(QString()); });
  connect(pass_, &QLineEdit::returnPressed, this, &CompressPanel::submit);
  connect(pass2_, &QLineEdit::returnPressed, this, &CompressPanel::submit);
  pl->addWidget(pass_);
  pl->addWidget(pass2_);
  root->addWidget(passRow_);

  // Buttons.
  auto *buttons = new QHBoxLayout;
  buttons->addStretch(1);
  auto *cancel = new QPushButton(tr("Cancel"));
  cancel->setFocusPolicy(Qt::NoFocus);
  auto *go = new QPushButton(tr("Compress"));
  go->setObjectName(QStringLiteral("BannerAccept")); // the accent button of the theme
  go->setFocusPolicy(Qt::NoFocus);
  connect(cancel, &QPushButton::clicked, this, &CompressPanel::dismiss);
  connect(go, &QPushButton::clicked, this, &CompressPanel::submit);
  buttons->addWidget(cancel);
  buttons->addWidget(go);
  root->addLayout(buttons);

  if (fmts.isEmpty()) {
    go->setEnabled(false);
    ext_->setText(tr("no archive tools found"));
    levelRow_->hide();
  } else {
    const QString last = QSettings().value(QStringLiteral("archive/format"), fmts.first().id).toString();
    selectFormat(mango::archive::formatById(last) != nullptr ? last : fmts.first().id);
  }

  host_->installEventFilter(this);
  layout()->activate();
  adjustSize();
  reposition();
  show();
  raise();
  mango::anim::appear(this);
  name_->setFocus();
  name_->selectAll();
}

void CompressPanel::selectFormat(const QString &id) {
  const mango::archive::Format *f = mango::archive::formatById(id);
  if (f == nullptr) {
    return;
  }
  formatId_ = id;
  const auto &fmts = mango::archive::formats();
  for (int i = 0; i < fmts.size(); ++i) {
    if (fmts[i].id == id) {
      group_->buttons().value(i)->setChecked(true);
    }
  }
  ext_->setText(f->ext);
  const bool canEncrypt = id == QLatin1String("zip") || id == QLatin1String("7z");
  passRow_->setVisible(canEncrypt);
  if (!canEncrypt) {
    pass_->clear();
    pass2_->clear();
  }
  const bool hasLevel = f->maxLevel > f->minLevel;
  levelRow_->setVisible(hasLevel);
  if (hasLevel) {
    level_->setRange(f->minLevel, f->maxLevel);
    level_->setValue(QSettings().value(QStringLiteral("archive/level/") + id, f->defLevel).toInt());
  }
  updateLevelText();
  layout()->activate();
  adjustSize();
  reposition();
}

void CompressPanel::updateLevelText() {
  const int v = level_->value();
  QString hint = tr("balanced");
  if (v == level_->minimum()) {
    hint = tr("fastest");
  } else if (v == level_->maximum()) {
    hint = tr("smallest");
  }
  levelText_->setText(QString::number(v) + QStringLiteral("  ·  ") + hint);
}

void CompressPanel::submit() {
  const mango::archive::Format *f = mango::archive::formatById(formatId_);
  if (f == nullptr) {
    return;
  }
  QString stem = name_->text().trimmed();
  stem.remove(QLatin1Char('/'));
  if (stem.endsWith(f->ext, Qt::CaseInsensitive)) {
    stem.chop(f->ext.size()); // the user typed the extension as well
  }
  if (stem.isEmpty()) {
    stem = defaultStem_;
  }
  const int level = f->maxLevel > f->minLevel ? level_->value() : f->defLevel;
  const bool canEncrypt = formatId_ == QLatin1String("zip") || formatId_ == QLatin1String("7z");
  const QString password = canEncrypt ? pass_->text() : QString();
  if (!password.isEmpty() && password != pass2_->text()) { // a typo would lock the archive for good
    pass2_->setStyleSheet(QStringLiteral("border:1px solid #E06C75;"));
    pass2_->setFocus();
    return;
  }
  QSettings s;
  s.setValue(QStringLiteral("archive/format"), formatId_);
  if (f->maxLevel > f->minLevel) {
    s.setValue(QStringLiteral("archive/level/") + formatId_, level);
  }
  emit requested(stem, formatId_, level, password);
  pass_->clear();
  pass2_->clear();
  dismiss();
}

void CompressPanel::dismiss() {
  if (dismissed_) {
    return;
  }
  dismissed_ = true;
  emit closed();
  mango::anim::disappear(this, [this] {
    hide();
    deleteLater();
  });
}

void CompressPanel::reposition() {
  move(std::max(8, (host_->width() - width()) / 2), std::max(8, (host_->height() - height()) / 3));
}

bool CompressPanel::eventFilter(QObject *o, QEvent *e) {
  if (o == host_ && e->type() == QEvent::Resize) {
    reposition();
  }
  return QFrame::eventFilter(o, e);
}

void CompressPanel::keyPressEvent(QKeyEvent *e) {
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