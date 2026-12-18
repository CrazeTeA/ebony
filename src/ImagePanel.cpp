#include "ImagePanel.hpp"
#include "Anim.hpp"
#include "CloseButton.hpp"
#include "ImageConvert.hpp"
#include "Theme.hpp"
#include <QButtonGroup>
#include <QCoreApplication>
#include <QFileInfo>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QPushButton>
#include <QSettings>
#include <QSlider>
#include <QVBoxLayout>
#include <algorithm>

ImagePanel::ImagePanel(const QStringList &paths, QWidget *host) : QFrame(host), host_(host) {
  setObjectName(QStringLiteral("Overlay"));
  setFocusPolicy(Qt::StrongFocus);
  setFixedWidth(std::clamp(host->width() / 3, 360, 440));

  auto *root = new QVBoxLayout(this);
  root->setContentsMargins(16, 12, 10, 14);
  root->setSpacing(10);

  auto *header = new QHBoxLayout;
  auto *names = new QVBoxLayout;
  names->setSpacing(1);
  auto *title = new QLabel(tr("Convert images"));
  QFont f = title->font();
  f.setBold(true);
  title->setFont(f);
  auto *sub = new QLabel(paths.size() == 1 ? QFileInfo(paths.first()).fileName() : tr("%1 images").arg(paths.size()));
  sub->setStyleSheet(QStringLiteral("color:%1;").arg(mango::theme::textDim.name()));
  names->addWidget(title);
  names->addWidget(sub);
  auto *closeBtn = new CloseButton;
  closeBtn->setFixedSize(24, 24);
  closeBtn->setFocusPolicy(Qt::NoFocus);
  connect(closeBtn, &QAbstractButton::clicked, this, &ImagePanel::dismiss);
  header->addLayout(names, 1);
  header->addWidget(closeBtn, 0, Qt::AlignTop);
  root->addLayout(header);

  auto *line = new QFrame;
  line->setFixedHeight(1);
  line->setStyleSheet(QStringLiteral("background:%1;").arg(mango::theme::border.name()));
  root->addWidget(line);

  // Formats: chips (only the formats Qt can write here).
  auto *chips = new QGridLayout;
  chips->setSpacing(6);
  group_ = new QButtonGroup(this);
  group_->setExclusive(true);
  const QString chipStyle = QStringLiteral("QPushButton{padding:4px 10px;}QPushButton:checked{border-color:%1;color:%1;}")
                                .arg(mango::theme::accent.name());
  const auto &fmts = mango::imageconv::formats();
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

  // Quality (hidden for formats without one).
  qualityRow_ = new QWidget;
  qualityRow_->setStyleSheet(QStringLiteral("background:transparent;"));
  auto *qr = new QHBoxLayout(qualityRow_);
  qr->setContentsMargins(0, 0, 0, 0);
  auto *cap = new QLabel(tr("Quality"));
  cap->setStyleSheet(QStringLiteral("color:%1;").arg(mango::theme::textDim.name()));
  quality_ = new QSlider(Qt::Horizontal);
  quality_->setRange(1, 100);
  quality_->setFocusPolicy(Qt::NoFocus);
  qualityText_ = new QLabel;
  qualityText_->setMinimumWidth(130);
  connect(quality_, &QSlider::valueChanged, this, [this] { updateQualityText(); });
  qr->addWidget(cap);
  qr->addWidget(quality_, 1);
  qr->addWidget(qualityText_);
  root->addWidget(qualityRow_);

  if (mango::imageconv::canKeepMetadata()) {
    meta_ = new QPushButton(tr("Keep photo data (EXIF, GPS, dates)"));
    meta_->setCheckable(true);
    meta_->setChecked(QSettings().value(QStringLiteral("convert/meta"), true).toBool());
    meta_->setFocusPolicy(Qt::NoFocus);
    meta_->setStyleSheet(chipStyle);
    meta_->setToolTip(tr("Key: M"));
    root->addWidget(meta_, 0, Qt::AlignLeft);
  }

  auto *buttons = new QHBoxLayout;
  buttons->addStretch(1);
  auto *cancel = new QPushButton(QCoreApplication::translate("CompressPanel", "Cancel"));
  cancel->setFocusPolicy(Qt::NoFocus);
  auto *go = new QPushButton(tr("Convert"));
  go->setObjectName(QStringLiteral("BannerAccept")); // the accent button of the theme
  go->setFocusPolicy(Qt::NoFocus);
  connect(cancel, &QPushButton::clicked, this, &ImagePanel::dismiss);
  connect(go, &QPushButton::clicked, this, &ImagePanel::submit);
  buttons->addWidget(cancel);
  buttons->addWidget(go);
  root->addLayout(buttons);

  if (fmts.isEmpty()) {
    go->setEnabled(false);
    qualityRow_->hide();
  } else {
    const QString last = QSettings().value(QStringLiteral("convert/format"), fmts.first().id).toString();
    selectFormat(mango::imageconv::formatById(last) != nullptr ? last : fmts.first().id);
  }

  host_->installEventFilter(this);
  layout()->activate();
  adjustSize();
  reposition();
  show();
  raise();
  mango::anim::appear(this);
  setFocus();
}

void ImagePanel::selectFormat(const QString &id) {
  const mango::imageconv::Format *f = mango::imageconv::formatById(id);
  if (f == nullptr) {
    return;
  }
  formatId_ = id;
  const auto &fmts = mango::imageconv::formats();
  for (int i = 0; i < fmts.size(); ++i) {
    if (fmts[i].id == id) {
      group_->buttons().value(i)->setChecked(true);
    }
  }
  qualityRow_->setVisible(f->lossy);
  if (f->lossy) {
    quality_->setValue(QSettings().value(QStringLiteral("convert/quality/") + id, f->defQuality).toInt());
  }
  updateQualityText();
  layout()->activate();
  adjustSize();
  reposition();
}

void ImagePanel::stepFormat(int d) {
  const auto &fmts = mango::imageconv::formats();
  for (int i = 0; i < fmts.size(); ++i) {
    if (fmts[i].id == formatId_) {
      selectFormat(fmts[(i + d + fmts.size()) % fmts.size()].id);
      return;
    }
  }
}

void ImagePanel::updateQualityText() {
  const int v = quality_->value();
  QString hint = QCoreApplication::translate("CompressPanel", "balanced");
  if (v <= 40) {
    hint = tr("smaller file");
  } else if (v >= 90) {
    hint = tr("best quality");
  }
  qualityText_->setText(QString::number(v) + QStringLiteral("  ·  ") + hint);
}

void ImagePanel::submit() {
  const mango::imageconv::Format *f = mango::imageconv::formatById(formatId_);
  if (f == nullptr) {
    return;
  }
  const int q = f->lossy ? quality_->value() : f->defQuality;
  QSettings s;
  s.setValue(QStringLiteral("convert/format"), formatId_);
  if (f->lossy) {
    s.setValue(QStringLiteral("convert/quality/") + formatId_, q);
  }
  const bool keep = meta_ != nullptr && meta_->isChecked();
  if (meta_ != nullptr) {
    s.setValue(QStringLiteral("convert/meta"), keep);
  }
  emit requested(formatId_, q, keep);
  dismiss();
}

void ImagePanel::dismiss() {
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

void ImagePanel::reposition() {
  move(std::max(8, (host_->width() - width()) / 2), std::max(8, (host_->height() - height()) / 3));
}

bool ImagePanel::eventFilter(QObject *o, QEvent *e) {
  if (o == host_ && e->type() == QEvent::Resize) {
    reposition();
  }
  return QFrame::eventFilter(o, e);
}

void ImagePanel::keyPressEvent(QKeyEvent *e) {
  switch (e->key()) {
  case Qt::Key_Escape:
    dismiss();
    return;
  case Qt::Key_Return:
  case Qt::Key_Enter:
    submit();
    return;
  case Qt::Key_M:
    if (meta_ != nullptr) {
      meta_->toggle();
    }
    return;
  case Qt::Key_Left:
    stepFormat(-1);
    return;
  case Qt::Key_Right:
    stepFormat(1);
    return;
  case Qt::Key_Up:
  case Qt::Key_Down:
    if (qualityRow_->isVisible()) {
      quality_->setValue(quality_->value() + (e->key() == Qt::Key_Up ? 5 : -5));
    }
    return;
  default:
    QFrame::keyPressEvent(e);
  }
}
