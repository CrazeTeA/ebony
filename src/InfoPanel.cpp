#include "InfoPanel.hpp"
#include "CloseButton.hpp"
#include "Theme.hpp"
#include <QDateTime>
#include <QFileInfo>
#include <QFontMetrics>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QLocale>
#include <QMimeDatabase>
#include <QPainter>
#include <QSet>
#include <QVBoxLayout>
#include <QtConcurrent>
#include <algorithm>
#include "Anim.hpp"

namespace {
constexpr int kCaptionW = 76; // width of the caption column
constexpr int kSideMargins = 26;
constexpr int kGap = 12;

QString permString(QFileDevice::Permissions p) {
  struct Bit {
    QFileDevice::Permission perm;
    char c;
  };
  static const Bit bits[] = {{QFileDevice::ReadOwner, 'r'}, {QFileDevice::WriteOwner, 'w'},
                             {QFileDevice::ExeOwner, 'x'},  {QFileDevice::ReadGroup, 'r'},
                             {QFileDevice::WriteGroup, 'w'}, {QFileDevice::ExeGroup, 'x'},
                             {QFileDevice::ReadOther, 'r'}, {QFileDevice::WriteOther, 'w'},
                             {QFileDevice::ExeOther, 'x'}};
  QString s;
  for (const Bit &b : bits) {
    s += p.testFlag(b.perm) ? QLatin1Char(b.c) : QLatin1Char('-');
  }
  return s;
}

QString permOctal(QFileDevice::Permissions p) {
  const auto digit = [&](QFileDevice::Permission r, QFileDevice::Permission w, QFileDevice::Permission x) {
    return (p.testFlag(r) ? 4 : 0) + (p.testFlag(w) ? 2 : 0) + (p.testFlag(x) ? 1 : 0);
  };
  return QString::number(digit(QFileDevice::ReadOwner, QFileDevice::WriteOwner, QFileDevice::ExeOwner)) +
         QString::number(digit(QFileDevice::ReadGroup, QFileDevice::WriteGroup, QFileDevice::ExeGroup)) +
         QString::number(digit(QFileDevice::ReadOther, QFileDevice::WriteOther, QFileDevice::ExeOther));
}

QString when(const QDateTime &dt) {
  return dt.isValid() ? QLocale().toString(dt, QLocale::ShortFormat) : QStringLiteral("—");
}

QString shortSize(qint64 bytes) { return QLocale().formattedDataSize(bytes, 1, QLocale::DataSizeSIFormat); }

QString exactSize(qint64 bytes) {
  const QLocale loc;
  return shortSize(bytes) + QStringLiteral("  (") + loc.toString(bytes) + QStringLiteral(" B)");
}
} // namespace

KindIcon::KindIcon(QWidget *parent) : QWidget(parent) {
  setFixedSize(32, 32);
  setStyleSheet(QStringLiteral("background:transparent;")); // the global QSS would paint a solid background
}

void KindIcon::paintEvent(QPaintEvent *) {
  QPainter p(this);
  mango::icons::paint(&p, kind_, rect().adjusted(2, 2, -2, -2)); // painted with the colors of the current theme
}

InfoPanel::InfoPanel(const QStringList &paths, QWidget *host)
    : QFrame(host), host_(host), cancel_(std::make_shared<std::atomic<bool>>(false)) {
  setObjectName(QStringLiteral("Overlay")); // the same card look as the command palette
  setFocusPolicy(Qt::StrongFocus);
  setFixedWidth(std::clamp(host->width() / 3, 340, 400));

  auto *root = new QVBoxLayout(this);
  root->setContentsMargins(16, 12, 10, 14);
  root->setSpacing(10);

  // Header: icon, the name with the type and size under it, the close cross.
  auto *header = new QHBoxLayout;
  header->setSpacing(10);
  icon_ = new KindIcon;
  auto *names = new QVBoxLayout;
  names->setSpacing(1);
  title_ = new QLabel;
  QFont f = title_->font();
  f.setBold(true);
  title_->setFont(f);
  title_->setTextInteractionFlags(Qt::TextSelectableByMouse);
  subtitle_ = new QLabel;
  subtitle_->setStyleSheet(QStringLiteral("color:%1;").arg(mango::theme::textDim.name()));
  names->addWidget(title_);
  names->addWidget(subtitle_);
  auto *closeBtn = new CloseButton;
  closeBtn->setFixedSize(24, 24);
  closeBtn->setFocusPolicy(Qt::NoFocus);
  connect(closeBtn, &QAbstractButton::clicked, this, &InfoPanel::dismiss);
  header->addWidget(icon_, 0, Qt::AlignTop);
  header->addLayout(names, 1);
  header->addWidget(closeBtn, 0, Qt::AlignTop);
  root->addLayout(header);

  auto *line = new QFrame;
  line->setFixedHeight(1);
  line->setStyleSheet(QStringLiteral("background:%1;").arg(mango::theme::border.name()));
  root->addWidget(line);

  grid_ = new QGridLayout;
  grid_->setHorizontalSpacing(kGap);
  grid_->setVerticalSpacing(5);
  grid_->setColumnMinimumWidth(0, kCaptionW);
  grid_->setColumnStretch(1, 1);
  root->addLayout(grid_);

  connect(&watcher_, &QFutureWatcher<mango::fsutil::Totals>::finished, this, [this] {
    const mango::fsutil::Totals t = watcher_.result();
    const QLocale loc;
    const QString dots = t.cancelled ? QStringLiteral("…") : QString();
    subtitle_->setText(base_ + QStringLiteral(" · ") + shortSize(t.bytes) + dots);
    subtitle_->setToolTip(exactSize(t.bytes));
    if (containsValue_ != nullptr) {
      const qint64 dirs = single_ ? t.dirs - 1 : t.dirs; // a single folder does not contain itself
      containsValue_->setText(
          tr("%1 files, %2 folders").arg(loc.toString(t.files)).arg(loc.toString(std::max<qint64>(dirs, 0))));
    }
    adjustSize();
    reposition();
  });

  if (paths.size() == 1) {
    single_ = true;
    buildSingle(paths.first());
  } else {
    buildMulti(paths);
  }

  host_->installEventFilter(this); // keep the card positioned when the window is resized
  layout()->activate();
  adjustSize();
  reposition();
  show();
  raise();
  mango::anim::appear(this);
  setFocus();
}

InfoPanel::~InfoPanel() {
  cancel_->store(true);
  watcher_.waitForFinished();
}

void InfoPanel::reposition() {
  const int x = std::max(8, (host_->width() - width()) / 2);
  const int y = std::max(8, (host_->height() - height()) / 3);
  move(x, y);
}

bool InfoPanel::eventFilter(QObject *o, QEvent *e) {
  if (o == host_ && e->type() == QEvent::Resize) {
    reposition();
  }
  return QFrame::eventFilter(o, e);
}

void InfoPanel::keyPressEvent(QKeyEvent *e) {
  if (e->key() == Qt::Key_Escape) {
    dismiss();
    return;
  }
  QFrame::keyPressEvent(e);
}

void InfoPanel::dismiss() {
  if (dismissed_) {
    return;
  }
  dismissed_ = true;
  emit closed(); // the pane takes the keyboard focus back
  mango::anim::disappear(this, [this] {
    hide();
    deleteLater();
  });
}

QString InfoPanel::fit(const QString &s) const {
  return QFontMetrics(font()).elidedText(s, Qt::ElideMiddle, std::max(80, width() - kSideMargins - kCaptionW - kGap));
}

QLabel *InfoPanel::addRow(const QString &caption, const QString &value, const QString &tip) {
  auto *c = new QLabel(caption);
  c->setStyleSheet(QStringLiteral("color:%1;").arg(mango::theme::textDim.name()));
  auto *v = new QLabel(value);
  v->setTextInteractionFlags(Qt::TextSelectableByMouse);
  if (!tip.isEmpty()) {
    v->setToolTip(tip);
  }
  grid_->addWidget(c, row_, 0, Qt::AlignLeft | Qt::AlignTop);
  grid_->addWidget(v, row_, 1, Qt::AlignLeft | Qt::AlignTop);
  ++row_;
  return v;
}

void InfoPanel::setHeader(const QString &title, mango::icons::Kind kind) {
  icon_->setKind(kind);
  const int avail = std::max(80, width() - 16 - 10 - 32 - 10 - 24 - 10);
  title_->setText(QFontMetrics(title_->font()).elidedText(title, Qt::ElideMiddle, avail));
  title_->setToolTip(title);
}

void InfoPanel::buildSingle(const QString &path) {
  const QFileInfo fi(path);
  const bool isDir = fi.isDir();
  const QMimeDatabase db;
  const QMimeType mt = isDir ? db.mimeTypeForName(QStringLiteral("inode/directory")) : db.mimeTypeForFile(fi);
  const QString type = mt.comment().isEmpty() ? mt.name() : mt.comment();
  const QString name = fi.fileName().isEmpty() ? path : fi.fileName();
  setHeader(name, isDir ? mango::icons::Kind::Folder : mango::icons::kindForSuffix(fi.suffix().toLower()));

  base_ = type;
  if (isDir) {
    subtitle_->setText(type + QStringLiteral(" · ") + tr("calculating…"));
    containsValue_ = addRow(tr("Contains"), tr("calculating…"));
    startTotals({path});
  } else {
    subtitle_->setText(type + QStringLiteral(" · ") + shortSize(fi.size()));
    subtitle_->setToolTip(exactSize(fi.size()));
  }
  if (fi.isSymLink()) {
    addRow(tr("Link to"), fit(fi.symLinkTarget()), fi.symLinkTarget());
  }
  addRow(tr("Location"), fit(fi.absolutePath()), fi.absolutePath());
  addRow(tr("Modified"), when(fi.lastModified()));
  addRow(tr("Created"), when(fi.birthTime()));
  addRow(tr("Accessed"), when(fi.lastRead()));
  addRow(tr("Access"), permString(fi.permissions()) + QStringLiteral(" (") + permOctal(fi.permissions()) +
                           QStringLiteral(") · ") + fi.owner() + QLatin1Char(':') + fi.group());
}

void InfoPanel::buildMulti(const QStringList &paths) {
  int files = 0;
  int dirs = 0;
  QSet<QString> parents;
  for (const QString &p : paths) {
    const QFileInfo fi(p);
    (fi.isDir() ? dirs : files) += 1;
    parents.insert(fi.absolutePath());
  }
  setHeader(tr("%1 items").arg(paths.size()), mango::icons::kindForSuffix(QString()));
  base_ = tr("%1 files, %2 folders").arg(files).arg(dirs);
  subtitle_->setText(base_ + QStringLiteral(" · ") + tr("calculating…"));
  const QString where = parents.size() == 1 ? *parents.begin() : tr("Various folders");
  addRow(tr("Location"), fit(where), where);
  containsValue_ = addRow(tr("Contents"), tr("calculating…"));
  startTotals(paths);
}

// One background job for everything; the destructor cancels it.
void InfoPanel::startTotals(const QStringList &paths) {
  const auto cancel = cancel_;
  watcher_.setFuture(QtConcurrent::run([paths, cancel] {
    mango::fsutil::Totals sum;
    const QSet<QString> mounts = mango::fsutil::remoteMounts();
    for (const QString &p : paths) {
      const QFileInfo fi(p);
      if (fi.isDir()) {
        const mango::fsutil::Totals t =
            mango::fsutil::folderTotals(p, [&cancel] { return cancel->load(); }, &mounts);
        sum.bytes += t.bytes;
        sum.files += t.files;
        sum.dirs += t.dirs + 1; // the folder itself
        if (t.cancelled) {
          sum.cancelled = true;
          break;
        }
      } else {
        sum.bytes += fi.size();
        ++sum.files;
      }
    }
    return sum;
  }));
}