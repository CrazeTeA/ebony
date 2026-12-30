#include "Tags.hpp"
#include "Udisks.hpp"
#include <QSet>
#include "MainWindow.hpp"
#include "Archive.hpp"
#include "Banner.hpp"
#include "CommandPalette.hpp"
#include "CompressPanel.hpp"
#include "FileSystemPane.hpp"
#include "Keymap.hpp"
#include "OperationQueue.hpp"
#include "OperationsPanel.hpp"
#include "PasswordPanel.hpp"
#include "Plugins.hpp"
#include "PreviewPanel.hpp"
#include "Sidebar.hpp"
#include "TabbedPane.hpp"
#include "Theme.hpp"
#include <QApplication>
#include <QBoxLayout>
#include <QClipboard>
#include <QCursor>
#include <QDesktopServices>
#include <QDir>
#include <QFileInfo>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QMenu>
#include <QMimeData>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QProcess>
#include <QPushButton>
#include <QSettings>
#include <QShortcut>
#include <QSplitter>
#include <QStandardPaths>
#include <QStatusBar>
#include <QStorageInfo>
#include <QTimer>
#include <QUrl>
#include <QVBoxLayout>
#include <QVariantAnimation>
#include <QtConcurrent>
#include <algorithm>
#include <cmath>
#include <functional>
#include <QLabel>
#include "SettingsPanel.hpp"
#include "ShortcutsPanel.hpp"
#include "TagPanel.hpp"
#include <QAbstractItemView>
#include <QStyleHints>
#include "Settings.hpp"
#include "Anim.hpp"
#include "Language.hpp"
#include "ImageConvert.hpp"
#include "ImagePanel.hpp"
#include "StartupTrace.hpp"
#include <QDebug>
#include <QElapsedTimer>

namespace {
// EBONY_TRACE_ZEN=1: how long the frames of the zen animations take; one line is printed when an animation ends.
bool zenTraceOn() {
  static const bool on = qEnvironmentVariableIntValue("EBONY_TRACE_ZEN") > 0;
  return on;
}

struct ZenFrames {
  int n = 0;
  qint64 workNs = 0;
  qint64 maxWorkNs = 0;
  qint64 maxGapNs = 0;
  QElapsedTimer last;
};
ZenFrames g_zenFrames[2];

void zenFrame(int part, qint64 workNs) {
  if (!zenTraceOn()) {
    return;
  }
  ZenFrames &f = g_zenFrames[part];
  if (f.n == 0) {
    f.last.start();
  } else {
    f.maxGapNs = std::max(f.maxGapNs, f.last.nsecsElapsed());
    f.last.restart();
  }
  ++f.n;
  f.workNs += workNs;
  f.maxWorkNs = std::max(f.maxWorkNs, workNs);
}

void zenFramesEnd(int part, const QObject *root) {
  if (!zenTraceOn()) {
    return;
  }
  ZenFrames &f = g_zenFrames[part];
  if (f.n > 0) {
    qInfo().noquote() << QStringLiteral("[zen] %1: %2 frames, our work avg %3 ms max %4 ms, longest gap %5 ms, objects %6")
                             .arg(part == 0 ? QStringLiteral("sidebar") : QStringLiteral("top"))
                             .arg(f.n)
                             .arg(f.workNs / 1e6 / f.n, 0, 'f', 2)
                             .arg(f.maxWorkNs / 1e6, 0, 'f', 2)
                             .arg(f.maxGapNs / 1e6, 0, 'f', 1)
                             .arg(root->findChildren<QObject *>().size());
  }
  f = ZenFrames();
}
} // namespace

namespace {
// Runs in a thread pool: QStorageInfo calls statvfs, which can block on a hung
// network mount, so it must stay off the GUI thread.
DriveList listDrives() {
  static const QStringList skip{QStringLiteral("/boot"), QStringLiteral("/efi"),
                                QStringLiteral("/var"),  QStringLiteral("/usr"),
                                QStringLiteral("/etc"),  QStringLiteral("/home"),
                                QStringLiteral("/snap"), QStringLiteral("/opt"),
                                QStringLiteral("/tmp"),  QStringLiteral("/srv"),
                                QStringLiteral("/run/user")};
  DriveList out;
  for (const QStorageInfo &v : QStorageInfo::mountedVolumes()) {
    if (!v.isValid() || !v.isReady()) {
      continue;
    }
    // Real block devices only (ext4, btrfs, ntfs3, fuseblk, vfat...).
    const QString dev = QString::fromUtf8(v.device());
    if (!dev.startsWith(QLatin1String("/dev/")) || dev.startsWith(QLatin1String("/dev/loop")) ||
        dev.startsWith(QLatin1String("/dev/zram"))) {
      continue;
    }
    const QString root = v.rootPath();
    if (root == QLatin1String("/")) {
      continue; // the root is already in the "System" section
    }
    bool system = false;
    for (const QString &s : skip) {
      const QString prefix = s + QLatin1Char('/');
      if (root == s || root.startsWith(prefix)) {
        system = true;
        break;
      }
    }
    if (system) {
      continue;
    }
    bool seen = false;
    for (const auto &d : out) {
      if (d.second == root) {
        seen = true;
      }
    }
    if (seen) {
      continue;
    }
    QString label = v.name();
    if (label.isEmpty()) {
      label = dev.section(QLatin1Char('/'), -1);
    }
    out.push_back({label, root});
  }
  // Removable drives that are not mounted yet (the mounted ones are listed above): "udisks:<object>".
  QSet<QString> mountedDevices;
  for (const QStorageInfo &m : QStorageInfo::mountedVolumes()) {
    mountedDevices.insert(QString::fromUtf8(m.device()));
  }
  for (const auto &v : mango::udisks::removableVolumes()) {
    if (v.mountPoint.isEmpty() && !mountedDevices.contains(v.device)) {
      out.push_back({v.label, QStringLiteral("udisks:") + v.object});
    }
  }
  return out;
}

const QString kGnomeCopied = QStringLiteral("x-special/gnome-copied-files");
constexpr int kMaxRecents = 20;
  constexpr int kMaxHistory = 200;

  // A folder or a path inside an archive: history skips only what has disappeared.
  bool navigable(const QString &p) {
    mango::archive::Split s;
    return QFileInfo(p).isDir() || mango::archive::splitVirtual(p, &s);
  }

// Preview width: ~20% of the content area, but 240..420 px. Until the user drags the splitter
// (property userSized) it is recomputed on every resize; all other width goes to the main panel.
void fitPreview(QSplitter *root, const QWidget *preview) {
  if (root->property("userSized").toBool() || preview->isHidden()) {
    return;
  }
  const int total = root->width();
  if (total < 400) {
    return;
  }
  const int pw = std::clamp(total / 5, 240, 420);
  root->setSizes({total - pw, pw});
}

// One look for all context menus: rounded corners, theme colors (read at the moment of showing).
void styleMenu(QMenu &menu) {
  using namespace mango::theme;
  menu.setWindowFlags(menu.windowFlags() | Qt::FramelessWindowHint | Qt::NoDropShadowWindowHint);
  menu.setAttribute(Qt::WA_TranslucentBackground);
  menu.setStyleSheet((QStringLiteral("QMenu{background:%1;border:1px solid %2;border-radius:10px;padding:5px;}"
                                    "QMenu::item{padding:6px 22px 6px 12px;border-radius:6px;color:%3;}"
                                    "QMenu::item:selected{background:%2;}"
                                    "QMenu::item:disabled{color:%4;}"
                                    "QMenu::separator{height:1px;background:%2;margin:5px 8px;}")
                         .arg(surface.name(), elevated.name(), text.name(), textDim.name())) + mango::theme::themeQss); // the [qss] of the theme goes last
}

  // The sidebar grows out of the left edge or shrinks back into it; the list next to it follows its width.
  // While it moves, the layout does not hide it (the property "sliding").
  void slideSidebar(QWidget *sb, bool show) {
    auto *old = sb->findChild<QVariantAnimation *>(QStringLiteral("SidebarSlide"), Qt::FindDirectChildrenOnly);
    int full = sb->property("fullWidth").toInt();
    if (old != nullptr) {
      old->stop();
      old->setObjectName(QString());
    } else {
      full = sb->maximumWidth();
      sb->setProperty("fullWidth", full);
    }
    const int from = sb->isVisible() ? sb->width() : 1;
    sb->setProperty("sliding", true);
    if (show) {
      sb->setFixedWidth(std::max(1, from));
      sb->show();
    }
    auto *a = new QVariantAnimation(sb);
    a->setObjectName(QStringLiteral("SidebarSlide"));
    a->setStartValue(std::max(1, from));
    a->setEndValue(show ? full : 1);
    a->setDuration(mango::anim::scaled(220));
    a->setEasingCurve(show ? QEasingCurve::OutCubic : QEasingCurve::InOutCubic);
    QObject::connect(a, &QVariantAnimation::valueChanged, sb, [sb](const QVariant &v) { sb->setFixedWidth(std::max(1, v.toInt())); });
    QObject::connect(a, &QAbstractAnimation::finished, sb, [sb, a, show, full] {
      a->setObjectName(QString());
      sb->setFixedWidth(full);
      sb->setProperty("sliding", false);
      if (!show) {
        sb->hide();
      }
    });
    a->start(QAbstractAnimation::DeleteWhenStopped);
  }

  // Mouse side buttons: the lists accept the click themselves and it never reaches the window,
  // so the application sees it first.
  class MouseNav : public QObject {
  public:
    MouseNav(QObject *parent, std::function<bool(QWidget *, bool)> go) : QObject(parent), go_(std::move(go)) {}

  protected:
    // The whole click belongs to the history: the press goes back or forward, and the moves and the release while
    // the button is held are not passed on (a list takes them for selecting or dragging the item under the cursor).
    bool eventFilter(QObject *o, QEvent *e) override {
      const QEvent::Type t = e->type();
      if (t != QEvent::MouseButtonPress && t != QEvent::MouseButtonRelease && t != QEvent::MouseButtonDblClick &&
          t != QEvent::MouseMove) {
        return false;
      }
      const auto *me = static_cast<QMouseEvent *>(e);
      if (t == QEvent::MouseMove) {
        return held_ && (me->buttons() & (Qt::BackButton | Qt::ForwardButton)) != 0;
      }
      if (me->button() != Qt::BackButton && me->button() != Qt::ForwardButton) {
        return false;
      }
      if (t == QEvent::MouseButtonRelease) {
        const bool swallow = held_;
        held_ = false;
        return swallow;
      }
      auto *w = qobject_cast<QWidget *>(o);
      held_ = w != nullptr && go_(w, me->button() == Qt::ForwardButton); // a quick second click is a double click event
      return held_;
    }

  private:
    std::function<bool(QWidget *, bool)> go_;
    bool held_ = false;
  };

// Theme change animation: a snapshot of the old look lies on top of the window and the new look shows
// through it. The style comes from the new theme (field reveal): a circle from the corner with the theme
// name, a "matrix" of dots, or a vertical wipe.
class ThemeReveal : public QWidget {
public:
  ThemeReveal(QWidget *host, const QPixmap &snap, const QPoint &origin)
      : QWidget(host), snap_(snap), origin_(origin) {
    setAttribute(Qt::WA_TransparentForMouseEvents);
    // The global QSS paints the background of every QWidget: without this the hole would show the
    // background color instead of the interface.
    setStyleSheet(QStringLiteral("background:transparent;"));
    setGeometry(host->rect());
    const QRect r = host->rect();
    const auto dist = [&](const QPoint &c) {
      return std::hypot(static_cast<double>(origin.x() - c.x()), static_cast<double>(origin.y() - c.y()));
    };
    maxR_ = std::max({dist(r.topLeft()), dist(r.topRight()), dist(r.bottomLeft()), dist(r.bottomRight())});
    anim_ = new QVariantAnimation(this);
    anim_->setStartValue(0.0);
    anim_->setEasingCurve(QEasingCurve::InOutCubic);
    connect(anim_, &QVariantAnimation::valueChanged, this, [this](const QVariant &v) {
      progress_ = v.toDouble();
      update();
    });
    connect(anim_, &QAbstractAnimation::finished, this, &QObject::deleteLater);
  }

  // Called after the theme is applied: the animation style is set by the new theme.
  void start() {
    using mango::theme::RevealStyle;
    style_ = mango::theme::revealStyle;
    switch (style_) {
    case RevealStyle::Wipe:
      anim_->setEndValue(static_cast<double>(width()));
        anim_->setDuration(mango::anim::scaled(650));
      break;
    case RevealStyle::Dots:
      anim_->setEndValue(maxR_ + kBand + 4.0);
      anim_->setDuration(mango::anim::scaled(950));
      break;
    default:
      anim_->setEndValue(maxR_ + 4.0);
      anim_->setDuration(mango::anim::scaled(700));
      break;
    }
    show();
    raise();
    anim_->start();
  }

protected:
  void paintEvent(QPaintEvent *) override {
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    switch (style_) {
    case mango::theme::RevealStyle::Wipe: paintWipe(p); break;
    case mango::theme::RevealStyle::Dots: paintDots(p); break;
    default: paintCircle(p); break;
    }
  }

private:
  static constexpr double kBand = 160.0; // width of the dotted edge
  static constexpr int kCell = 12;       // step of the dot matrix

  // The old look stays only outside the circle of radius progress_.
  void drawOutsideCircle(QPainter &p) {
    QPainterPath area;
    area.addRect(rect());
    QPainterPath hole;
    hole.addEllipse(QPointF(origin_), progress_, progress_);
    p.setClipPath(area.subtracted(hole));
    p.setCompositionMode(QPainter::CompositionMode_Source); // replaces what is under it, with its transparency
    p.drawPixmap(rect(), snap_);
    p.setCompositionMode(QPainter::CompositionMode_SourceOver);
    p.setClipping(false);
  }

  void paintCircle(QPainter &p) {
    drawOutsideCircle(p);
    if (progress_ > 1.0) {
      QColor c = mango::theme::accent;
      c.setAlpha(static_cast<int>(120.0 * (1.0 - std::min(1.0, progress_ / maxR_))));
      p.setPen(QPen(c, 2.0));
      p.setBrush(Qt::NoBrush);
      p.drawEllipse(QPointF(origin_), progress_, progress_);
    }
  }

  // Dot matrix: at the wave edge the dots shrink from full size (outside) to zero (inside).
  void paintDots(QPainter &p) {
    drawOutsideCircle(p);
    const double inner = progress_ - kBand;
    const int x0 = std::max(0, static_cast<int>((origin_.x() - progress_) / kCell));
    const int x1 = std::min(width() / kCell, static_cast<int>((origin_.x() + progress_) / kCell));
    const int y0 = std::max(0, static_cast<int>((origin_.y() - progress_) / kCell));
    const int y1 = std::min(height() / kCell, static_cast<int>((origin_.y() + progress_) / kCell));
    p.setPen(Qt::NoPen);
    p.setBrush(mango::theme::accent);
    for (int cy = y0; cy <= y1; ++cy) {
      for (int cx = x0; cx <= x1; ++cx) {
        const QPointF c(cx * kCell + kCell / 2.0, cy * kCell + kCell / 2.0);
        const double d = std::hypot(c.x() - origin_.x(), c.y() - origin_.y());
        if (d > progress_ || d < inner) {
          continue;
        }
        const double s = (d - inner) / kBand; // 0 = inner edge, 1 = outer edge
        const double rr = kCell * 0.5 * s;
        p.drawEllipse(c, rr, rr);
      }
    }
  }

  // The old look moves out to the right: the new theme is already on the left, the border is an accent line.
  void paintWipe(QPainter &p) {
    const double x = progress_;
    p.setClipRect(QRectF(x, 0, width() - x, height()));
    p.setCompositionMode(QPainter::CompositionMode_Source); // replaces what is under it, with its transparency
    p.drawPixmap(rect(), snap_);
    p.setCompositionMode(QPainter::CompositionMode_SourceOver);
    p.setClipping(false);
    if (x > 1.0 && x < width()) {
      p.setPen(QPen(mango::theme::accent, 2.0));
      p.drawLine(QPointF(x, 0), QPointF(x, height()));
    }
  }

  QPixmap snap_;
  QPoint origin_;
  QVariantAnimation *anim_;
  mango::theme::RevealStyle style_ = mango::theme::RevealStyle::Circle;
  double maxR_ = 0.0;
  double progress_ = 0.0; // wave radius (circle, dots) or border X position (wipe)
};
} // namespace

MainWindow::MainWindow() {
  startup::mark("MainWindow: begin");
  setStyleSheet(mango::theme::styleSheet()); // qualified: otherwise this is QWidget::styleSheet()
  startup::mark("stylesheet");
  resize(1200, 720);
  loadStore(); // bookmarks and recents are needed already at the first sidebar build
  {
    Settings &st = Settings::instance();
    vim_ = st.flag(QStringLiteral("vimMode"));
    grid_ = st.flag(QStringLiteral("view/grid"));
    userPreview_ = st.flag(QStringLiteral("view/preview"));
    userSidebar_ = st.flag(QStringLiteral("view/sidebar"));
  }

  sidebar_ = new Sidebar;
  sidebar_->setVimMode(vim_);

  // Two areas with tabs; every new tab goes through wirePane().
  const auto wire = [this](FileSystemPane *p) { wirePane(p); };
  areaL_ = new TabbedPane(wire);
  areaR_ = new TabbedPane(wire);
  active_ = areaL_->addTab(QString());
  areaR_->addTab(QString());
  areaR_->hide();
  rebuildSidebar();
  startup::mark("sidebar and tabs");

  for (TabbedPane *a : {areaL_, areaR_}) {
    // The tab changed: if this is the active area (or the active tab was closed), follow it.
    connect(a, &TabbedPane::currentPaneChanged, this, [this, a](FileSystemPane *p) {
      const TabbedPane *cur = areaOf(active_);
      if (cur == nullptr || cur == a) {
        setActivePane(p);
      }
    });
    connect(a, &TabbedPane::paneRemoved, this, [this](FileSystemPane *p) { history_.remove(p); });
  }

  panes_ = new QSplitter;
  panes_->addWidget(areaL_);
  panes_->addWidget(areaR_);
  panes_->setChildrenCollapsible(false);
  panes_->setHandleWidth(6);

  preview_ = new PreviewPanel;
  preview_->setMinimumWidth(220);
  startup::mark("preview panel");

  connect(sidebar_, &Sidebar::pathRequested, this, [this](const QString &p) {
    if (p.startsWith(QLatin1String("udisks:"))) { // a drive that is not mounted: mount it, then open it
      const QString obj = p.mid(7);
      banner_->showBusy(tr("Mounting…"));
      auto *w = new QFutureWatcher<QPair<QString, QString>>(this);
      connect(w, &QFutureWatcherBase::finished, this, [this, w] {
        const QPair<QString, QString> r = w->result();
        w->deleteLater();
        refreshDrives();
        if (r.first.isEmpty()) {
          banner_->showInfo(tr("Cannot mount: %1").arg(r.second), 4000);
          return;
        }
        banner_->showInfo(tr("Mounted: %1").arg(r.first), 2000);
        active_->setPath(r.first);
        active_->focusView();
      });
      w->setFuture(QtConcurrent::run([obj] {
        QString err;
        const QString mp = mango::udisks::mount(obj, &err);
        return QPair<QString, QString>(mp, err);
      }));
      return;
    }
    if (p.startsWith(QLatin1String("tag:"))) {
      active_->showTag(p.mid(4));
      active_->focusView();
      return;
    }
    active_->setPath(p);
    active_->focusView();
  });
  connect(sidebar_, &Sidebar::escapeRequested, this, [this] { active_->focusView(); });
  // Files dropped on a place, bookmark or drive in the sidebar.
  connect(sidebar_, &Sidebar::filesDropped, this, &MainWindow::handleDrop);

  // Sidebar context menu (right click on a place, bookmark or drive).
  sidebar_->setContextMenuPolicy(Qt::CustomContextMenu);
  connect(sidebar_, &QWidget::customContextMenuRequested, this, [this](const QPoint &pos) {
    const QPoint vp = sidebar_->viewport()->mapFrom(sidebar_, pos);
    QListWidgetItem *it = sidebar_->itemAt(vp);
    if (it == nullptr) {
      return;
    }
    const QString path = it->data(Qt::UserRole).toString();
    if (path.isEmpty()) {
      return; // section header
    }
    if (path.startsWith(QLatin1String("udisks:"))) { // a drive that is not mounted
      QMenu driveMenu(this);
      styleMenu(driveMenu);
      driveMenu.addAction(tr("Mount"), this, [this, path] { emit sidebar_->pathRequested(path); });
      driveMenu.exec(sidebar_->viewport()->mapToGlobal(vp));
      return;
    }
    if (path.startsWith(QLatin1String("tag:"))) { // a tag: its colour, its place in the list
      const QString tagName = path.mid(4);
      QMenu tagMenu(this);
      styleMenu(tagMenu);
      tagMenu.addAction(tr("Change colour…"), this, [this, tagName] {
        delete findChild<TagPanel *>(QString(), Qt::FindDirectChildrenOnly);
        auto *panel = new TagPanel(this, tagName, mango::tags::color(tagName));
        connect(panel, &TagPanel::accepted, this, [this](const QString &n, const QColor &c) {
          mango::tags::setColor(n, c);
          rebuildSidebar();
          for (FileSystemPane *p : allPanes()) {
            for (QAbstractItemView *v : p->findChildren<QAbstractItemView *>()) {
              v->viewport()->update();
            }
          }
        });
        connect(panel, &TagPanel::closed, this, [this] {
          if (active_ != nullptr) {
            active_->focusView();
          }
        });
      });
      tagMenu.addAction(tr("Remove tag from the list"), this, [this, tagName] {
        mango::tags::removeKnown(tagName);
        rebuildSidebar();
        registerBookmarks();
      });
      tagMenu.exec(sidebar_->viewport()->mapToGlobal(vp));
      return;
    }
    QMenu menu(this);
    styleMenu(menu);
    menu.addAction(tr("Open"), this, [this, path] {
      active_->setPath(path);
      active_->focusView();
    });
    menu.addAction(tr("Open in new tab"), this, [this, path] {
      TabbedPane *a = areaOf(active_);
      (a != nullptr ? a : areaL_)->addTab(path);
    });
    menu.addAction(tr("Open in other pane"), this, [this, path] {
      TabbedPane *from = areaOf(active_);
      if (!areaR_->isVisible()) {
        toggleDual();
      }
      TabbedPane *other = (from == areaR_) ? areaL_ : areaR_;
      other->current()->setPath(path);
      other->current()->focusView();
    });
    menu.addAction(tr("Open terminal here"), this, [this, path] { openTerminal(path); });
    menu.addSeparator();
    menu.addAction(tr("Copy path"), this, [this, path] {
      QGuiApplication::clipboard()->setText(path);
      banner_->showInfo(tr("Path copied"), 2000);
    });
    if (bookmarks_.contains(path)) {
      menu.addAction(tr("Remove bookmark"), this, [this, path] {
        bookmarks_.removeAll(path);
        saveStore();
        rebuildSidebar();
        registerBookmarks();
        banner_->showInfo(tr("Bookmark removed"), 2000);
      });
    }
    for (const auto &v : mango::udisks::removableVolumes()) { // a quick call: "Eject" only for removable drives
      if (!v.mountPoint.isEmpty() && QDir::cleanPath(v.mountPoint) == QDir::cleanPath(path)) {
        menu.addSeparator();
        menu.addAction(tr("Eject"), this, [this, path] { ejectDrive(path); });
        break;
      }
    }
    if (!isProtectedFolder(path) && QFileInfo(path).isDir()) {
      menu.addSeparator();
      menu.addAction(tr("Move folder to trash…"), this, [this, path] { trashFolder(path); });
    }
    menu.exec(sidebar_->viewport()->mapToGlobal(vp));
  });

  // The sidebar stays outside the splitter: otherwise fixedWidth leaves an empty strip.
  // The preview keeps its own width (stretch 0); all window growth goes to the main panel (stretch 1).
  root_ = new QSplitter;
  root_->addWidget(panes_);
  root_->addWidget(preview_);
  root_->setStretchFactor(0, 1);
  root_->setStretchFactor(1, 0);
  root_->setChildrenCollapsible(false);
  root_->setHandleWidth(6);
  // splitterMoved is emitted only by mouse dragging, not by setSizes().
  connect(root_, &QSplitter::splitterMoved, this, [this] { root_->setProperty("userSized", true); });

  // The operation queue and its panel: between the main area and the status bar.
  queue_ = new OperationQueue(this);
  ops_ = new OperationsPanel(queue_);
  startup::mark("operations queue");

  auto *content = new QWidget;
  auto *h = new QHBoxLayout(content);
  h->setContentsMargins(0, 0, 0, 0);
  h->setSpacing(8);
  h->addWidget(sidebar_);
  h->addWidget(root_, 1);

  auto *central = new QWidget;
  auto *v = new QVBoxLayout(central);
  v->setContentsMargins(8, 8, 8, 8);
  v->setSpacing(8);
  v->addWidget(content, 1);
  v->addWidget(ops_);
  setCentralWidget(central);
  statusBar()->setSizeGripEnabled(false);

  // Theme name in the bottom-right corner: a click switches to the next theme.
  using mango::theme::ThemeManager;
  ThemeManager &tm = ThemeManager::instance();
  themeChip_ = new QPushButton(tm.current().name);
  themeChip_->setObjectName(QStringLiteral("ThemeChip"));
  themeChip_->setFlat(true);
  themeChip_->setFocusPolicy(Qt::NoFocus); // focus stays in the file list
  themeChip_->setCursor(Qt::PointingHandCursor);
  themeChip_->setToolTip(tr("Theme · click or %1 for next").arg(keymap::hint(QStringLiteral("toggleTheme"))));
  statusBar()->addPermanentWidget(themeChip_);
  vimChip_ = new QLabel(QStringLiteral("VIM"));
  vimChip_->setObjectName(QStringLiteral("VimChip"));
  vimChip_->setText(QStringLiteral("VIM"));
  vimChip_->setVisible(vim_);
  statusBar()->addPermanentWidget(vimChip_);
  connect(themeChip_, &QPushButton::clicked, this, [this] { cycleTheme(); });

  // Settings and the key bindings can be reached with the mouse. The bindings card also opens on the first
  // launches (until "Don't show at startup" is ticked in it).
  const auto showShortcuts = [this] {
    delete findChild<ShortcutsPanel *>(QString(), Qt::FindDirectChildrenOnly);
    auto *panel = new ShortcutsPanel(this);
    connect(panel, &ShortcutsPanel::settingsRequested, this, [this] { openSettings(); });
    connect(panel, &ShortcutsPanel::closed, this, [this] {
      if (active_ != nullptr) {
        active_->focusView();
      }
    });
  };
  const auto chip = [this](const QString &text, const QString &tip) {
    auto *b = new QPushButton(text);
    b->setObjectName(QStringLiteral("ThemeChip"));
    b->setFlat(true);
    b->setFocusPolicy(Qt::NoFocus);
    b->setCursor(Qt::PointingHandCursor);
    b->setToolTip(tip);
    return b;
  };
  auto *shortcutsChip = chip(tr("Shortcuts"), tr("Keyboard shortcuts"));
  auto *settingsChip = chip(tr("Settings"), tr("Settings · %1").arg(keymap::hint(QStringLiteral("settings"))));
  statusBar()->insertPermanentWidget(0, shortcutsChip);
  statusBar()->insertPermanentWidget(1, settingsChip);
  connect(shortcutsChip, &QPushButton::clicked, this, showShortcuts);
  connect(settingsChip, &QPushButton::clicked, this, [this] { openSettings(); });
  QTimer::singleShot(600, this, [showShortcuts] {
    if (!QSettings().value(QStringLiteral("ui/hideShortcuts"), false).toBool()) {
      showShortcuts();
    }
  });

  // Follow the light / dark mode of the system (off by default): the theme named in the Settings card is applied.
  const auto followSystem = [this] {
    Settings &st = Settings::instance();
    if (!st.flag(QStringLiteral("appearance/followSystem"))) {
      return;
    }
    const bool dark = QGuiApplication::styleHints()->colorScheme() != Qt::ColorScheme::Light;
    const QString want =
        st.text(dark ? QStringLiteral("appearance/themeDark") : QStringLiteral("appearance/themeLight"));
    const QStringList names = mango::theme::ThemeManager::instance().names();
    for (const QString &n : names) {
      if (n.compare(want, Qt::CaseInsensitive) == 0) {
        switchTheme(n, true);
        return;
      }
    }
  };
  connect(QGuiApplication::styleHints(), &QStyleHints::colorSchemeChanged, this, followSystem);
  connect(&Settings::instance(), &Settings::changed, this, [followSystem](const QString &key) {
    if (key == QLatin1String("appearance/followSystem") || key == QLatin1String("appearance/themeLight") ||
        key == QLatin1String("appearance/themeDark")) {
      followSystem();
    }
  });
  QTimer::singleShot(0, this, followSystem);

  // Hot reload: ebony.conf was edited while the program runs. The bindings, the switches and the theme are applied
  // at once; a value is applied only if it differs from the current state, so our own writes do not loop.
  Settings::instance().watchFile();
  connect(&Settings::instance(), &Settings::reloaded, this, [this] {
    QSettings keys;
    keys.beginGroup(QStringLiteral("keys"));
    for (QShortcut *s : findChildren<QShortcut *>()) {
      const QString action = s->property("keymapAction").toString();
      if (!action.isEmpty() && keys.contains(action)) {
        s->setKey(QKeySequence::fromString(keys.value(action).toString(), QKeySequence::PortableText));
      }
    }
    keys.endGroup();
    const QSettings st;
    const bool wantVim = st.value(QStringLiteral("vimMode"), vim_).toBool();
    if (wantVim != vim_) {
      toggleVim();
    }
    const QString theme = st.value(QStringLiteral("theme/name")).toString();
    if (!theme.isEmpty() && !Settings::instance().flag(QStringLiteral("appearance/followSystem")) &&
        theme.compare(mango::theme::ThemeManager::instance().current().name, Qt::CaseInsensitive) != 0) {
      switchTheme(theme, true);
    }
  });

  banner_ = new Banner(this, statusBar()->sizeHint().height() + 12);
  startup::mark("status bar, banner");

  // Archives (extract, compress) go through the operation queue: progress, pause and cancel are in its
  // panel. The manager only reports what it found before queuing, listings and files opened from archives.
  archives_ = new ArchiveManager(queue_, this);
  connect(archives_, &ArchiveManager::done, this,
          [this](const QString &t, bool ok) { banner_->showInfo(t, ok ? 3500 : 8000); });
  connect(archives_, &ArchiveManager::passwordRequested, this,
          [this](int token, const QString &name, bool wrong) {
            delete findChild<PasswordPanel *>(QString(), Qt::FindDirectChildrenOnly); // one card at a time
            auto *panel = new PasswordPanel(token, name, wrong, this);
            connect(panel, &PasswordPanel::submitted, archives_, &ArchiveManager::submitPassword);
            connect(panel, &PasswordPanel::cancelled, archives_, &ArchiveManager::cancelPassword);
            connect(panel, &PasswordPanel::closed, this, [this] { active_->focusView(); });
});
  // The contents of an archive that a pane has opened as a folder.
  connect(archives_, &ArchiveManager::listed, this,
          [this](const QString &archive, const QList<mango::archive::Entry> &entries, const QString &error,
                 qulonglong tag) {
            for (FileSystemPane *p : allPanes()) {
              if (tag != 0 && reinterpret_cast<quintptr>(p) == static_cast<quintptr>(tag)) {
                p->setArchiveEntries(archive, entries, error);
              }
            }
          });
  connect(archives_, &ArchiveManager::entryReady, this,
          [](const QString &path) { QDesktopServices::openUrl(QUrl::fromLocalFile(path)); });

  // Result of a queued operation: "Copied 3 items to Documents · 1 renamed".
  connect(queue_, &OperationQueue::jobFinished, this,
          [this](const OperationQueue::JobInfo &info, const QString &summary) {
            if (plugins_ != nullptr) {
              plugins_->operationFinished(info.state == OperationQueue::State::Done, summary);
            }
            if (info.state == OperationQueue::State::Done) {
              if (!info.silent) {
                banner_->showInfo(summary, 3500);
              }
            } else if (info.state == OperationQueue::State::Failed && !info.passwordNeeded) {
              banner_->showInfo(summary, 8000);
            }
          });

  palette_ = new CommandPalette(this);
  setupCommands();
  startup::mark("palette and commands");
  plugins_ = new PluginManager(this, centralWidget(), palette_);
  connect(plugins_, &PluginManager::message, this, [this](const QString &t, int ms) { banner_->showInfo(t, ms); });
  plugins_->setContextProvider([this] { return mango::plugins::Context{active_->selectedPaths(), active_->path()}; });
  plugins_->setNavigator([this](const QString &p) { active_->setPath(p); });
  connect(queue_, &OperationQueue::changed, this, [this] { plugins_->setBusy(queue_->hasActive()); });
  startup::mark("plugins");
  registerBookmarks();
  startup::mark("bookmarks");
  rebuildRecents();
  startup::mark("recents");
  rebuildThemeCommands();
  startup::mark("theme commands");
  connect(&tm, &ThemeManager::changed, this, [this](const QString &name) {
    themeChip_->setText(name);
    rebuildThemeCommands(); // the "current" mark in the palette
  });
  connect(&tm, &ThemeManager::listChanged, this, [this] { rebuildThemeCommands(); });

  // Quick operations (trash) bypass the queue: the result is shown in a banner.
  connect(&opWatcher_, &QFutureWatcher<mango::fileops::OpResult>::finished, this, [this] {
    const mango::fileops::OpResult r = opWatcher_.result();
    QString msg = (r.ok == 0 && r.failed == 0) ? tr("Nothing to do") : opDoneText_.arg(r.ok);
    if (r.failed > 0) {
      msg += tr("  ·  Errors: %1 (%2)").arg(r.failed).arg(r.firstError);
    }
    banner_->showInfo(msg, r.failed > 0 ? 8000 : 3500);
    if (plugins_ != nullptr) {
      plugins_->operationFinished(r.failed == 0, msg);
    }
  });

  // Drives: polled in the background every 4 seconds; the sidebar is rebuilt on change.
  connect(&drivesWatcher_, &QFutureWatcher<DriveList>::finished, this, [this] {
    const DriveList d = drivesWatcher_.result();
    if (d != drives_) {
      drives_ = d;
      rebuildSidebar();
      registerBookmarks();
    }
    if (drivesWatcher_.property("again").toBool()) {
      drivesWatcher_.setProperty("again", false);
      refreshDrives();
    }
  });
  drivesTimer_ = new QTimer(this);
  drivesTimer_->setInterval(Settings::instance().number(QStringLiteral("drives/interval")) * 1000);
  connect(drivesTimer_, &QTimer::timeout, this, &MainWindow::refreshDrives);
  drivesTimer_->start();
  connect(&Settings::instance(), &Settings::changed, this, &MainWindow::onSettingChanged);
  refreshDrives();
  // Drives that come and go are seen at once; the timer above stays for what UDisks2 does not report.
  mango::udisks::watch(this, [this] { refreshDrives(); });
  startup::mark("drives");

  // Bindings are read from ~/.config/ebony/ebony.conf, section [keys]; an empty value = not assigned.
  // The shortcut object exists also for an empty key: a key assigned later in the Settings card works at once.
  const auto bind = [this](const QString &action, auto fn) {
    auto *s = new QShortcut(keymap::get(action), this);
    s->setContext(Qt::ApplicationShortcut);
    s->setProperty("keymapAction", action);
    connect(s, &QShortcut::activated, this, fn);
  };
  bind(QStringLiteral("palette"), [this] { palette_->openPalette(); });
  bind(QStringLiteral("dual"), [this] { toggleDual(); });
  bind(QStringLiteral("sidebar"),
       [this] { Settings::instance().set(QStringLiteral("view/sidebar"), !userSidebar_); });
  bind(QStringLiteral("focusSidebar"), [this] {
    Settings::instance().set(QStringLiteral("view/sidebar"), true);
    if (zen_) {
      zenShown_[0] = true; // in the zen mode the sidebar has to appear before it can take the focus
      applyZen();
    }
    sidebar_->focusSidebar();
  });
  bind(QStringLiteral("bookmark"), [this] { toggleBookmark(); });
  bind(QStringLiteral("toggleTheme"), [this] { cycleTheme(); });
  bind(QStringLiteral("toggleVim"), [this] { toggleVim(); });
  bind(QStringLiteral("settings"), [this] { openSettings(); });
  bind(QStringLiteral("zen"), [this] { Settings::instance().set(QStringLiteral("view/zen"), !zen_); });
  bind(QStringLiteral("toggleGrid"), [this] { Settings::instance().set(QStringLiteral("view/grid"), !grid_); });
  bind(QStringLiteral("refresh"), [this] { active_->reload(); });
  bind(QStringLiteral("up"), [this] { active_->goUp(); });
  bind(QStringLiteral("back"), [this] { goBack(); });
  bind(QStringLiteral("forward"), [this] { goForward(); });
  bind(QStringLiteral("panes"), [this] { // switch between the left and the right area
    if (areaR_->isVisible()) {
      (areaOf(active_) == areaL_ ? areaR_ : areaL_)->current()->focusView();
    }
  });
  bind(QStringLiteral("newTab"), [this] { newTab(); });
  bind(QStringLiteral("closeTab"), [this] { closeTab(); });
  bind(QStringLiteral("reopenTab"), [this] { reopenTab(); });
  bind(QStringLiteral("nextTab"), [this] { cycleTab(1); });
  bind(QStringLiteral("prevTab"), [this] { cycleTab(-1); });
  bind(QStringLiteral("nextTabAlt"), [this] { cycleTab(1); });
  bind(QStringLiteral("prevTabAlt"), [this] { cycleTab(-1); });
  for (int i = 0; i < 9; ++i) {
    bind(QStringLiteral("tab%1").arg(i + 1), [this, i] { selectTab(i); });
  }

  // Zen mode: a tab was opened or switched, so the tab bar shows for a moment.
  for (TabbedPane *a : {areaL_, areaR_}) {
    connect(a, &TabbedPane::currentPaneChanged, this, [this] { zenFlash(); });
  }

  // A shortcut changed in the Settings card works at once.
  connect(keymap::notifier(), &KeymapNotifier::changed, this, [this](const QString &action) {
    const QList<QShortcut *> all = findChildren<QShortcut *>(QString(), Qt::FindDirectChildrenOnly);
    for (QShortcut *sc : all) {
      if (sc->property("keymapAction").toString() == action) {
        sc->setKey(keymap::get(action));
      }
    }
    if (action == QLatin1String("toggleTheme")) {
      themeChip_->setToolTip(tr("Theme · click or %1 for next").arg(keymap::hint(action)));
    }
  });

  setActivePane(areaL_->current());
  areaL_->current()->focusView();
  applyLayout();
  if (Settings::instance().flag(QStringLiteral("view/zen"))) {
    setZen(true);
  }
  tm.refreshSyntax(); // the preview highlighter is created after the theme was loaded: give it the theme palette
  startup::mark("end of the constructor");

  QCoreApplication::instance()->installEventFilter(new MouseNav(this, [this](QWidget *w, bool forward) {
    if (w->window() != this) {
      return false; // menus and dialogs
    }
    for (QWidget *p = w; p != nullptr; p = p->parentWidget()) {
      if (auto *pane = qobject_cast<FileSystemPane *>(p)) {
        setActivePane(pane); // in dual mode the button works on the pane under the cursor
        break;
      }
    }
    if (forward) {
      goForward();
    } else {
      goBack();
    }
    return true;
  }));

}

// ---------- Themes ----------

// Theme change: window snapshot -> apply the new theme underneath -> "erase" animation of the snapshot
// from the corner with the theme name. Switching again during the animation happens without it.
void MainWindow::switchTheme(const QString &name, bool animate) {
  using mango::theme::ThemeManager;
  ThemeManager &tm = ThemeManager::instance();
  if (name.compare(tm.current().name, Qt::CaseInsensitive) == 0) {
    return;
  }
  if (themeAnimating_) {
    animate = false;
  }
  if (!mango::anim::enabled() || !Settings::instance().flag(QStringLiteral("appearance/themeAnimation"))) {
    animate = false;
  }
  ThemeReveal *reveal = nullptr;
  if (animate && isVisible()) {
    const QPixmap snap = grab();
    const QPoint origin = themeChip_->mapTo(this, themeChip_->rect().center());
    reveal = new ThemeReveal(this, snap, origin);
    reveal->show(); // cover the window with the snapshot before applying the theme, so nothing flashes
    reveal->raise();
  }
  tm.apply(name);
  if (reveal != nullptr) {
    themeAnimating_ = true;
    connect(reveal, &QObject::destroyed, this, [this] { themeAnimating_ = false; });
    reveal->start(); // the animation style is taken from the theme that was just applied
  }
}

void MainWindow::cycleTheme() {
  using mango::theme::ThemeManager;
  const ThemeManager &tm = ThemeManager::instance();
  const QStringList names = tm.names();
  if (names.size() < 2) {
    return;
  }
  const int i = names.indexOf(tm.current().name);
  switchTheme(names[(i + 1) % names.size()]);
}

void MainWindow::toggleVim() {
  vim_ = !vim_;
  Settings::instance().set(QStringLiteral("vimMode"), vim_);
  for (FileSystemPane *p : allPanes()) {
    p->setVimMode(vim_);
  }
  sidebar_->setVimMode(vim_);
  vimChip_->setText(QStringLiteral("VIM"));
  vimChip_->setVisible(vim_);
  banner_->showInfo(vim_ ? tr("Vim mode on") : tr("Vim mode off"), 2000);
}

// The new process starts after a pause: the old one must release the socket of the running instance first.
void MainWindow::restartApp() {
  QProcess::startDetached(QStringLiteral("/bin/sh"),
                          {QStringLiteral("-c"), QStringLiteral("sleep 0.5; exec \"$0\""),
                           QCoreApplication::applicationFilePath()});
  QCoreApplication::quit();
}

// Every change of an option (from the Settings card, a shortcut or the palette) ends up here.
void MainWindow::onSettingChanged(const QString &key) {
  Settings &st = Settings::instance();
  if (key == QLatin1String("vimMode")) {
    if (vim_ != st.flag(key)) {
      toggleVim();
    }
  } else if (key == QLatin1String("view/grid")) {
    grid_ = st.flag(key);
    for (FileSystemPane *p : allPanes()) {
      p->setGridMode(grid_);
    }
  } else if (key == QLatin1String("view/preview")) {
    userPreview_ = st.flag(key);
    applyLayout();
  } else if (key.startsWith(QLatin1String("sidebar/"))) {
    rebuildSidebar();
  } else if (key == QLatin1String("view/sidebar")) {
    if (!zen_ && isVisible() && mango::anim::enabled()) {
      slideSidebar(sidebar_, Settings::instance().flag(key));
    }
    userSidebar_ = st.flag(key);
    applyLayout();
  } else if (key == QLatin1String("view/zen")) {
    setZen(st.flag(key));
  } else if (key == QLatin1String("ui/language")) {
    if (st.text(key) != mango::i18n::choice()) {
      banner_->ask(tr("Restart Ebony to change the language?"), tr("Restart"), [this] { restartApp(); });
    }
  }
}

void MainWindow::openSettings() {
  if (auto *old = findChild<SettingsPanel *>(QString(), Qt::FindDirectChildrenOnly)) {
  old->dismiss();// the same shortcut closes the card
    active_->focusView();
    return;
  }
  auto *panel = new SettingsPanel(this, plugins_);
  connect(panel, &SettingsPanel::themeRequested, this, [this](const QString &n) { switchTheme(n, true); });
  connect(panel, &SettingsPanel::closed, this, [this] { active_->focusView(); });
}

// Palette commands "Theme: <name>" for all themes found (refreshed when the themes folder changes).
void MainWindow::rebuildThemeCommands() {
  using mango::theme::ThemeManager;
  const ThemeManager &tm = ThemeManager::instance();
  const QString prefix = QStringLiteral("theme.");
  palette_->clearCommands(prefix);
  for (const QString &n : tm.names()) {
    const bool cur = n.compare(tm.current().name, Qt::CaseInsensitive) == 0;
    palette_->registerCommand({prefix + n, tr("Theme: ") + n, cur ? tr("current") : QString(),
                               [this, n] { switchTheme(n); }});
  }
}

// ---------- Tabs ----------

// Connects the signals of a new tab. Called by TabbedPane for every created pane.
// preview_/palette_/banner_ must not be touched here: they do not exist yet when the first tabs are created,
// so everything that uses them runs lazily, inside the signal handlers.
void MainWindow::wirePane(FileSystemPane *p) {
  connect(p, &FileSystemPane::activated, this, &MainWindow::setActivePane);
  connect(p, &FileSystemPane::pathChanged, this, [this, p](const QString &dir) {
    onPathChanged(p, dir);
    if (plugins_ != nullptr && p == active_) {
      plugins_->folderChanged(dir);
    }
    if (p == active_) {
      sidebar_->setCurrentPath(dir);
    }
  });
  connect(p, &FileSystemPane::summaryChanged, this, [this, p](const QString &s) {
    if (p == active_) {
      statusBar()->showMessage(s);
      if (plugins_ != nullptr) {
        plugins_->selectionMayHaveChanged();
      }
    }
  });
  connect(p, &FileSystemPane::currentFileChanged, this, [this, p](const QString &f) {
    if (p == active_ && !preview_->isHidden()) {
      preview_->showPath(f);
    }
  });
  connect(p, &FileSystemPane::copyRequested, this, [this] { copySelection(false); });
  connect(p, &FileSystemPane::cutRequested, this, [this] { copySelection(true); });
  connect(p, &FileSystemPane::pasteRequested, this, &MainWindow::pasteClipboard);
  connect(p, &FileSystemPane::pasteLinksRequested, this, &MainWindow::pasteAsSymlinks);
  connect(p, &FileSystemPane::deleteRequested, this, &MainWindow::deleteSelection);
  connect(p, &FileSystemPane::restoreRequested, this, &MainWindow::restoreFromTrash);
  connect(p, &FileSystemPane::emptyTrashRequested, this, &MainWindow::emptyTrash);
  connect(p, &FileSystemPane::dropRequested, this, &MainWindow::handleDrop); // Drag and Drop

  // Pane context menu.
  connect(p, &FileSystemPane::openInNewTabRequested, this, [this, p](const QString &dir) {
    if (TabbedPane *a = areaOf(p)) {
      a->addTab(dir);
    }
  });
  connect(p, &FileSystemPane::openInOtherPaneRequested, this, [this, p](const QString &dir) {
    TabbedPane *from = areaOf(p);
    if (!areaR_->isVisible()) {
      toggleDual(); // enables the second mode; the right area opens on the folder of the left one
    }
    TabbedPane *other = (from == areaR_) ? areaL_ : areaR_;
    other->current()->setPath(dir);
    other->current()->focusView();
  });
  connect(p, &FileSystemPane::bookmarkRequested, this, [this, p] {
    setActivePane(p); // the bookmark belongs to the folder of the pane where the menu was opened
    toggleBookmark();
  });
  connect(p, &FileSystemPane::openTerminalRequested, this, [this](const QString &dir) { openTerminal(dir); });
  connect(p, &FileSystemPane::message, this, [this](const QString &text) { banner_->showInfo(text, 2000); });
  connect(p, &FileSystemPane::askRequested, this,
          [this](const QString &text, const QString &label, std::function<void()> onAccept) {
            banner_->ask(text, label, std::move(onAccept));
          });
  connect(p, &FileSystemPane::vimStateChanged, this, [this](const QString &t) { vimChip_->setText(t); });
  connect(p, &FileSystemPane::tagsChanged, this, [this] {
    rebuildSidebar();
    registerBookmarks();
  });
  connect(p, &FileSystemPane::archiveAction, this,
          [this, p](const QString &action, const QStringList &paths, const QString &arg) {
            onArchiveAction(p, action, paths, arg);
          });

  history_[p].cur = p->path(); // starting point of this tab's history
  p->setCompact(compact_);     // a new tab inherits the current display mode
  p->setVimMode(vim_);
  p->setGridMode(grid_);
}

TabbedPane *MainWindow::areaOf(FileSystemPane *pane) const {
  for (TabbedPane *a : {areaL_, areaR_}) {
    if (a != nullptr && a->panes().contains(pane)) {
      return a;
    }
  }
  return nullptr;
}

QList<FileSystemPane *> MainWindow::allPanes() const {
  QList<FileSystemPane *> out;
  for (TabbedPane *a : {areaL_, areaR_}) {
    if (a != nullptr) {
      out += a->panes();
    }
  }
  return out;
}

void MainWindow::newTab() {
  TabbedPane *a = areaOf(active_);
  (a != nullptr ? a : areaL_)->addTab(active_->path()); // a copy of the current folder
}

void MainWindow::closeTab() {
  TabbedPane *a = areaOf(active_);
  if (a != nullptr && !a->closeCurrent()) {
    banner_->showInfo(tr("Can't close the last tab"), 2000);
  }
}

void MainWindow::reopenTab() {
  TabbedPane *a = areaOf(active_);
  if (a != nullptr && !a->reopenClosed()) {
    banner_->showInfo(tr("No closed tabs"), 2000);
  }
}

void MainWindow::cycleTab(int step) {
  if (TabbedPane *a = areaOf(active_)) {
    a->cycle(step);
  }
}

void MainWindow::selectTab(int index) {
  if (TabbedPane *a = areaOf(active_)) {
    a->selectTab(index);
  }
}

// Opens a terminal in dir. The command comes from ebony.conf (key "terminal", %d = the folder),
// then from $TERMINAL, otherwise the first installed terminal from a list of popular ones is used.
void MainWindow::openTerminal(const QString &dir) {
  const auto launch = [&dir](const QString &exe, QStringList args) {
    for (QString &a : args) {
      a.replace(QLatin1String("%d"), dir);
    }
    return QProcess::startDetached(exe, args, dir); // the working directory is dir even without an argument
  };

  const QSettings s;
  QString custom = s.value(QStringLiteral("terminal")).toString().trimmed();
  if (custom.isEmpty()) {
    custom = qEnvironmentVariable("TERMINAL").trimmed();
  }
  if (!custom.isEmpty()) {
    QStringList parts = QProcess::splitCommand(custom);
    if (!parts.isEmpty()) {
      const QString exe = parts.takeFirst();
      if (!QStandardPaths::findExecutable(exe).isEmpty() && launch(exe, parts)) {
        return;
      }
    }
  }

  static const QList<QPair<QString, QStringList>> known = {
      {QStringLiteral("foot"), {}},
      {QStringLiteral("kitty"), {QStringLiteral("--directory"), QStringLiteral("%d")}},
      {QStringLiteral("alacritty"), {QStringLiteral("--working-directory"), QStringLiteral("%d")}},
      {QStringLiteral("wezterm"), {QStringLiteral("start"), QStringLiteral("--cwd"), QStringLiteral("%d")}},
      {QStringLiteral("ghostty"), {QStringLiteral("--working-directory=%d")}},
      {QStringLiteral("gnome-terminal"), {QStringLiteral("--working-directory=%d")}},
      {QStringLiteral("konsole"), {QStringLiteral("--workdir"), QStringLiteral("%d")}},
      {QStringLiteral("xfce4-terminal"), {QStringLiteral("--working-directory=%d")}},
      {QStringLiteral("tilix"), {QStringLiteral("--working-directory=%d")}},
      {QStringLiteral("xterm"), {}},
  };
  for (const auto &t : known) {
    if (!QStandardPaths::findExecutable(t.first).isEmpty() && launch(t.first, t.second)) {
      return;
    }
  }
  banner_->showInfo(tr("No terminal found. Set \"terminal\" in ~/.config/ebony/ebony.conf"), 5000);
}

// ---------- Storage: bookmarks and recent folders ----------

void MainWindow::loadStore() {
  const QSettings s; // ~/.config/ebony/ebony.conf
  bookmarks_ = s.value(QStringLiteral("bookmarks")).toStringList();
  recents_ = s.value(QStringLiteral("recents")).toStringList();
}

void MainWindow::saveStore() const {
  QSettings s;
  s.setValue(QStringLiteral("bookmarks"), bookmarks_);
  s.setValue(QStringLiteral("recents"), recents_);
}

// ---------- Navigation: history, bookmarks, recents ----------

// Called on any folder change in any tab.
void MainWindow::onPathChanged(FileSystemPane *pane, const QString &dir) {
  History &h = history_[pane];
  if (!navigating_ && h.cur != dir) {
    if (!h.cur.isEmpty()) {
      h.back.push_back(h.cur);
      if (h.back.size() > Settings::instance().number(QStringLiteral("nav/historyLimit"))) {
        h.back.removeFirst();
      }
    }
    h.fwd.clear(); // a regular jump cuts off the "forward" branch, like in a browser
  }
  h.cur = dir;

  recents_.removeAll(dir);
  recents_.prepend(dir);
  while (recents_.size() > Settings::instance().number(QStringLiteral("nav/recentsLimit"))) {
    recents_.removeLast();
  }
  saveStore();
  if (palette_ != nullptr) {
    rebuildRecents();
  }
}

void MainWindow::goBack() {
  History &h = history_[active_];
  while (!h.back.isEmpty() && !navigable(h.back.last())) {
    h.back.removeLast(); // the folder was deleted: skip it
  }
  if (h.back.isEmpty()) {
    return;
  }
  const QString prev = h.back.takeLast();
  h.fwd.push_back(h.cur);
  navigating_ = true;
  active_->setPath(prev);
  navigating_ = false;
}

void MainWindow::goForward() {
  History &h = history_[active_];
  while (!h.fwd.isEmpty() && !navigable(h.fwd.last())) {
    h.fwd.removeLast();
  }
  if (h.fwd.isEmpty()) {
    return;
  }
  const QString next = h.fwd.takeLast();
  h.back.push_back(h.cur);
  navigating_ = true;
  active_->setPath(next);
  navigating_ = false;
}

// Add the current folder to the bookmarks, or remove it if it is already there.
// Bookmarks the selected folders; without a selection, the folder under the cursor, and when there is no
// folder there, the open one. If every target is already a bookmark they are removed, otherwise the missing
// ones are added.
void MainWindow::toggleBookmark() {
  QStringList dirs;
  for (const QString &p : active_->selectedPaths()) {
    if (QFileInfo(p).isDir() && !dirs.contains(p)) {
      dirs.append(p);
    }
  }
  if (dirs.isEmpty()) {
    const QString cur = active_->currentFile();
    dirs.append(!cur.isEmpty() && QFileInfo(cur).isDir() ? cur : active_->path());
  }
  bool allMarked = true;
  for (const QString &d : std::as_const(dirs)) {
    allMarked = allMarked && bookmarks_.contains(d);
  }
  for (const QString &d : std::as_const(dirs)) {
    if (allMarked) {
      bookmarks_.removeAll(d);
    } else if (!bookmarks_.contains(d)) {
      bookmarks_.append(d);
    }
  }
  const QString first = QFileInfo(dirs.first()).fileName().isEmpty() ? dirs.first() : QFileInfo(dirs.first()).fileName();
  const QString what = dirs.size() == 1 ? first : tr("%1 items").arg(dirs.size());
  banner_->showInfo(allMarked ? tr("Bookmark removed: %1").arg(what) : tr("Bookmark added: %1").arg(what), 2000);
  saveStore();
  rebuildSidebar();
  registerBookmarks();
}

// Recent folders as palette commands ("Recent: /path").
void MainWindow::rebuildRecents() {
  const QString prefix = QStringLiteral("recent.");
  palette_->clearCommands(prefix);
  for (const QString &p : std::as_const(recents_)) {
    const QString id = prefix + p;
    const QString title = tr("Recent: ") + p;
    palette_->registerCommand({id, title, tr("recent"), [this, p] {
                                 active_->setPath(p);
                                 active_->focusView();
                               }});
  }
}

void MainWindow::mousePressEvent(QMouseEvent *e) {
  // Mouse side buttons are not handled by the lists and arrive here.
  if (e->button() == Qt::BackButton) {
    goBack();
  } else if (e->button() == Qt::ForwardButton) {
    goForward();
  } else {
    QMainWindow::mousePressEvent(e);
  }
}

// ---------- File operations ----------

void MainWindow::copySelection(bool cut) {
  const QStringList paths = active_->selectedPaths();
  if (paths.isEmpty()) {
    return;
  }
  // System clipboard: compatible with Nautilus/Dolphin/Thunar.
  auto *md = new QMimeData;
  QList<QUrl> urls;
  QByteArray gnome = cut ? QByteArray("cut") : QByteArray("copy");
  for (const QString &p : paths) {
    const QUrl u = QUrl::fromLocalFile(p);
    urls << u;
    gnome += '\n' + u.toEncoded();
  }
  md->setUrls(urls);
  md->setData(kGnomeCopied, gnome);
  QGuiApplication::clipboard()->setMimeData(md);
  banner_->showInfo(cut ? tr("Cut: %1").arg(paths.size()) : tr("Copied to clipboard: %1").arg(paths.size()), 2000);
}

// Local paths from the clipboard; *cut = the "cut" flag. Empty if there is nothing to paste.
QStringList MainWindow::clipboardPaths(bool *cut) const {
  QStringList paths;
  const QMimeData *md = QGuiApplication::clipboard()->mimeData();
  if (md == nullptr || !md->hasUrls()) {
    banner_->showInfo(tr("Clipboard is empty"), 2000);
    return paths;
  }
  for (const QUrl &u : md->urls()) {
    if (u.isLocalFile()) {
      paths << u.toLocalFile();
    }
  }
  if (paths.isEmpty()) {
    banner_->showInfo(tr("No local files on the clipboard"), 2000);
  }
  *cut = QString::fromUtf8(md->data(kGnomeCopied)).startsWith(QLatin1String("cut"));
  return paths;
}

// Paste asks what to do when a name is taken (Replace / Skip / Keep both): policy Ask is the default.
void MainWindow::pasteClipboard() {
  bool cut = false;
  const QStringList paths = clipboardPaths(&cut);
  if (paths.isEmpty()) {
    return;
  }
  const auto policy = Settings::instance().text(QStringLiteral("files/conflict")) == QLatin1String("keepboth")
                          ? OperationQueue::ConflictPolicy::KeepBoth
                          : OperationQueue::ConflictPolicy::Ask;
  queue_->enqueue(cut ? OperationQueue::Kind::Move : OperationQueue::Kind::Copy, paths, active_->path(), policy);
  if (cut) {
    QGuiApplication::clipboard()->clear(); // after a cut + paste the clipboard is spent
  }
}

void MainWindow::pasteAsSymlinks() {
  bool cut = false;
  const QStringList paths = clipboardPaths(&cut);
  if (!paths.isEmpty()) {
    queue_->enqueue(OperationQueue::Kind::Symlink, paths, active_->path());
  }
}

void MainWindow::deleteSelection(bool permanent) {
  if (mango::fileops::isTrashRoot(active_->path())) {
    // Inside the trash Delete means "delete for good", together with the .trashinfo records.
    const QStringList items = active_->selectedPaths();
    if (items.isEmpty()) {
      return;
    }
    const QString what = items.size() == 1 ? QFileInfo(items.first()).fileName() : tr("%1 items").arg(items.size());
    banner_->ask(tr("Delete %1 permanently? This cannot be undone.").arg(what), tr("Delete"), [this, items] {
      runInstant(tr("Deleting…"), tr("Deleted: %1"), [items] { return mango::fileops::deleteFromTrash(items); });
    });
    return;
  }
  const QStringList paths = active_->selectedPaths();
  if (paths.isEmpty()) {
    return;
  }
  const QString what = paths.size() == 1 ? QFileInfo(paths.first()).fileName() : tr("%1 items").arg(paths.size());
  if (!permanent) {
    bool hasFolder = false;
    for (const QString &p : paths) {
      const QFileInfo fi(p);
      if (fi.isDir() && !fi.isSymLink()) {
        hasFolder = true;
        break;
      }
    }
    const auto toTrash = [this, paths] {
      runInstant(tr("Moving to trash…"), tr("Moved to trash: %1"),
                 [paths] { return mango::fileops::moveToTrash(paths); });
    };
    const QString confirm = Settings::instance().text(QStringLiteral("files/confirmTrash"));
    if (confirm == QLatin1String("never") || (confirm == QLatin1String("folders") && !hasFolder)) {
      toTrash();
      return;
    }
    const QString question = paths.size() == 1 ? tr("Move folder \"%1\" to the trash?").arg(what)
                                               : tr("Move %1 to the trash? Folders are included.").arg(what);
    banner_->ask(question, tr("Move to trash"), toTrash);
    return;
  }
  banner_->ask(tr("Delete %1 permanently? This cannot be undone.").arg(what), tr("Delete"),
               [this, paths] { queue_->enqueue(OperationQueue::Kind::Delete, paths, QString()); });
}

void MainWindow::openPaths(const QStringList &paths, bool startup) {
  bool reuseCurrent = startup;
  for (const QString &p : paths) {
    const QFileInfo fi(p);
    const QString dir = fi.isDir() ? fi.absoluteFilePath() : fi.absolutePath();
    if (!QFileInfo(dir).isDir() || active_ == nullptr) {
      continue;
    }
    FileSystemPane *pane = active_;
    if (reuseCurrent) {
      pane->setPath(dir);
      reuseCurrent = false;
    } else if (TabbedPane *area = areaOf(active_)) {
      pane = area->addTab(dir);
      setActivePane(pane);
    }
    if (!fi.isDir()) {
      pane->revealPath(fi.absoluteFilePath());
    }
  }
  // The window may be minimized or hidden behind others when a second launch hands over a path.
  setWindowState(windowState() & ~Qt::WindowMinimized);
  show();
  raise();
  activateWindow();
  if (active_ != nullptr) {
    active_->focusView();
  }
}

// Folders that are never offered for deletion from the sidebar: system roots, the home folder,
// the standard user folders and the mount points of drives.
bool MainWindow::isProtectedFolder(const QString &path) const {
  const QString p = QDir::cleanPath(path);
  if (p == QLatin1String("/") || p.count(QLatin1Char('/')) <= 1 || p == QDir::cleanPath(QDir::homePath())) {
    return true;
  }
  for (const auto loc : {QStandardPaths::HomeLocation, QStandardPaths::DocumentsLocation,
                         QStandardPaths::DownloadLocation, QStandardPaths::PicturesLocation,
                         QStandardPaths::MusicLocation, QStandardPaths::MoviesLocation,
                         QStandardPaths::DesktopLocation}) {
    if (QDir::cleanPath(QStandardPaths::writableLocation(loc)) == p) {
      return true;
    }
  }
  for (const auto &d : drives_) {
    if (QDir::cleanPath(d.second) == p) {
      return true;
    }
  }
  return false;
}

void MainWindow::trashFolder(const QString &path) {
  const QString name = QFileInfo(path).fileName();
  banner_->ask(tr("Move folder \"%1\" to the trash?").arg(name), tr("Move to trash"), [this, path] {
    if (active_->path() == path || active_->path().startsWith(path + QLatin1Char('/'))) {
      active_->setPath(QFileInfo(path).absolutePath()); // do not stay inside a folder that is going away
    }
    bookmarks_.removeAll(path);
    saveStore();
    rebuildSidebar();
    registerBookmarks();
    runInstant(tr("Moving to trash…"), tr("Moved to trash: %1"),
               [path] { return mango::fileops::moveToTrash(QStringList{path}); });
  });
}

// Archive commands of the pane context menu. Quick "Compress to ..." commands use the default name and level;
// an empty arg opens the compress card (name, format, level).
void MainWindow::onArchiveAction(FileSystemPane *pane, const QString &action, const QStringList &paths,
                                 const QString &arg) {
  if (paths.isEmpty()) {
    return;
  }
  mango::archive::Split vs; // inside an archive "the folder" is the folder that holds the archive
  const QString dir = mango::archive::splitVirtual(pane->path(), &vs) ? QFileInfo(vs.archive).absolutePath()
                                                                      : pane->path();
  if (action == QLatin1String("list")) {
    archives_->list(paths.first(), arg.toULongLong());
  } else if (action == QLatin1String("extract-entries")) { // paths: archive, destination, items...
    if (paths.size() > 2) {
      archives_->extractEntries(paths[0], paths[1], paths.mid(2));
    }
  } else if (action == QLatin1String("open-entry")) {
    archives_->openEntry(paths.first(), arg);
  }  else if (action == QLatin1String("extract-folder")) {
    archives_->extract(paths, dir, true);
  } else if (action == QLatin1String("extract-here")) {
    archives_->extract(paths, dir, false);
  } else if (action == QLatin1String("extract-to")) {
    archives_->extract(paths, arg, false);
  } else if (action == QLatin1String("compress")) {
    if (!arg.isEmpty()) {
      const mango::archive::Format *f = mango::archive::formatById(arg);
      if (f != nullptr) {
        archives_->compress(paths, dir, mango::archive::defaultStem(paths), arg, f->defLevel);
      }
      return;
    }
    delete findChild<CompressPanel *>(QString(), Qt::FindDirectChildrenOnly); // one card at a time
    auto *panel = new CompressPanel(paths, this);
    connect(panel, &CompressPanel::requested, this,
    [this, paths, dir](const QString &stem, const QString &fmt, int level, const QString &password) {
      archives_->compress(paths, dir, stem, fmt, level, password.toUtf8());
    });
    connect(panel, &CompressPanel::closed, pane, &FileSystemPane::focusView);
  }
}
// Drag and Drop: files were dropped on a pane or on a place in the sidebar. The action (Copy / Move / Link)
// is chosen by the modifiers. The work is queued, not done on the GUI thread. When a name is taken
// the new file is saved as name_copy (policy KeepBoth) without asking.
void MainWindow::handleDrop(const QStringList &paths, const QString &destDir, int action) {
  if (destDir.startsWith(QLatin1String("udisks:"))) {
    banner_->showInfo(tr("Mount the drive first"), 2500);
    return;
  }
  // Dropping on a tag of the sidebar: the files get the tag, nothing is copied or moved.
  if (destDir.startsWith(QLatin1String("tag:"))) {
    const QString tag = destDir.mid(4);
    int done = 0;
    int failed = 0;
    for (const QString &raw : paths) {
      const QString p = QDir::cleanPath(raw);
      QStringList cur = mango::tags::readNow(p);
      if (cur.contains(tag, Qt::CaseInsensitive)) {
        continue; // it has the tag already
      }
      cur << tag;
      if (mango::tags::write(p, cur)) {
        ++done;
      } else {
        ++failed;
      }
    }
    for (FileSystemPane *pane : allPanes()) {
      const QList<QAbstractItemView *> views = pane->findChildren<QAbstractItemView *>();
      for (QAbstractItemView *v : views) {
        v->viewport()->update(); // the dot of the new tag appears at once
      }
    }
    if (failed > 0) {
      banner_->showInfo(tr("Tags are not supported here, or the file cannot be changed"), 4000);
    } else if (done > 0) {
      banner_->showInfo(tr("Tagged %1: %2 item(s)").arg(tag).arg(done), 2500);
    }
    return;
  }
  const QString dest = QDir::cleanPath(destDir);
  QStringList ok;
  for (const QString &raw : paths) {
    const QString p = QDir::cleanPath(raw);
    const QFileInfo fi(p);
    if (fi.absolutePath() == dest) {
      continue; // already lies in this folder
    }
    if (fi.isDir() && (dest == p || dest.startsWith(p + QLatin1Char('/')))) {
      continue; // a folder cannot go into itself
    }
    ok << p;
  }
  if (ok.isEmpty()) {
    return; // nothing to do: stay silent
  }
  // Dropping on the trash: the .trashinfo record must be written, so use Qt's moveToTrash, not a plain move.
  const QString trash = QDir::homePath() + QStringLiteral("/.local/share/Trash/files");
  if (dest == QDir::cleanPath(trash)) {
    runInstant(tr("Moving to trash…"), tr("Moved to trash: %1"),
               [ok] { return mango::fileops::moveToTrash(ok); });
    return;
  }
  OperationQueue::Kind kind = OperationQueue::Kind::Copy;
  switch (static_cast<Qt::DropAction>(action)) {
  case Qt::MoveAction: kind = OperationQueue::Kind::Move; break;
  case Qt::LinkAction: kind = OperationQueue::Kind::Symlink; break;
  default: break;
  }
  queue_->enqueue(kind, ok, dest, OperationQueue::ConflictPolicy::KeepBoth);
}

// Short operations that bypass the queue: run in a thread pool, the banner shows progress and result.
void MainWindow::runInstant(const QString &busyText, const QString &doneText,
                            std::function<mango::fileops::OpResult()> job) {
  if (opWatcher_.isRunning()) {
    banner_->showInfo(tr("Another operation is still running"), 2500);
    return;
  }
  opDoneText_ = doneText;
  banner_->showBusy(busyText);
  opWatcher_.setFuture(QtConcurrent::run(std::move(job)));
}

// ---------- Sidebar ----------

void MainWindow::refreshDrives() {
  if (drivesWatcher_.isRunning()) {
    drivesWatcher_.setProperty("again", true); // a change came while the list was being read: read it once more
    return;
  }
  drivesWatcher_.setFuture(QtConcurrent::run(listDrives));
}

void MainWindow::ejectDrive(const QString &mountPoint) {
  const QString mp = QDir::cleanPath(mountPoint);
  const QList<mango::udisks::Volume> all = mango::udisks::removableVolumes();
  QString drive;
  bool canPowerOff = false;
  for (const auto &v : all) {
    if (!v.mountPoint.isEmpty() && QDir::cleanPath(v.mountPoint) == mp) {
      drive = v.drive;
      canPowerOff = v.canPowerOff;
    }
  }
  if (drive.isEmpty()) {
    return;
  }
  QList<mango::udisks::Volume> group; // all the volumes of this drive: a stick can have several
  for (const auto &v : all) {
    if (v.drive == drive) {
      group.push_back(v);
    }
  }
  // A panel that stands inside the drive leaves it, or the unmount fails: the target is busy.
  for (const auto &v : group) {
    if (v.mountPoint.isEmpty()) {
      continue;
    }
    const QString m = QDir::cleanPath(v.mountPoint);
    for (FileSystemPane *p : allPanes()) {
      const QString cur = QDir::cleanPath(p->path());
      if (cur == m || cur.startsWith(m + QLatin1Char('/'))) {
        p->setPath(QDir::homePath());
      }
    }
  }
  banner_->showBusy(tr("Ejecting…"));
  auto *w = new QFutureWatcher<QPair<bool, QString>>(this);
  connect(w, &QFutureWatcherBase::finished, this, [this, w] {
    const QPair<bool, QString> r = w->result();
    w->deleteLater();
    refreshDrives();
    if (r.first) {
      banner_->showInfo(tr("Safe to remove the drive"), 3000);
    } else {
      banner_->showInfo(tr("Cannot eject: %1").arg(r.second), 5000);
    }
  });
  w->setFuture(QtConcurrent::run([group, drive, canPowerOff] {
    QString err;
    for (const auto &v : group) {
      if (!v.mountPoint.isEmpty() && !mango::udisks::unmount(v.object, &err)) {
        return QPair<bool, QString>(false, err);
      }
    }
    if (canPowerOff && !mango::udisks::powerOff(drive, &err)) {
      return QPair<bool, QString>(false, err);
    }
    return QPair<bool, QString>(true, QString());
  }));
}

void MainWindow::rebuildSidebar() {
  using mango::icons::Kind;
  sidebar_->clear();
  Settings &st = Settings::instance();
  const bool showPlaces = st.flag(QStringLiteral("sidebar/places"));
  if (showPlaces) {
    sidebar_->addSection(tr("Places"));
  }
  const auto place = [this, showPlaces](QStandardPaths::StandardLocation loc, const QString &label, Kind kind) {
    const QString p = QStandardPaths::writableLocation(loc);
    if (showPlaces && !p.isEmpty() && QFileInfo::exists(p)) {
      sidebar_->addPlace(label, p, kind);
    }
  };
  place(QStandardPaths::HomeLocation, QStandardPaths::displayName(QStandardPaths::HomeLocation), Kind::Home);
  place(QStandardPaths::DocumentsLocation, QStandardPaths::displayName(QStandardPaths::DocumentsLocation),
        Kind::Documents);
  place(QStandardPaths::DownloadLocation, QStandardPaths::displayName(QStandardPaths::DownloadLocation),
        Kind::Downloads);
  place(QStandardPaths::PicturesLocation, QStandardPaths::displayName(QStandardPaths::PicturesLocation),
        Kind::Pictures);
  place(QStandardPaths::MusicLocation, QStandardPaths::displayName(QStandardPaths::MusicLocation), Kind::Music);
  place(QStandardPaths::MoviesLocation, tr("Videos"), Kind::Videos); // Qt calls this folder "Movies"

  QStringList shownBookmarks;
  for (const QString &b : std::as_const(bookmarks_)) {
    if (QFileInfo(b).isDir()) {
      shownBookmarks << b;
    }
  }
  if (st.flag(QStringLiteral("sidebar/bookmarks")) && !shownBookmarks.isEmpty()) {
    sidebar_->addSection(tr("Bookmarks"));
    for (const QString &b : std::as_const(shownBookmarks)) {
      const QString name = QFileInfo(b).fileName();
      sidebar_->addPlace(name.isEmpty() ? b : name, b, Kind::Folder);
    }
  }
  if (st.flag(QStringLiteral("sidebar/tags"))) {
    sidebar_->addSection(tr("Tags"));
    for (const QString &t : mango::tags::known()) {
      sidebar_->addTag(t, mango::tags::color(t));
    }
  }
  if (st.flag(QStringLiteral("sidebar/drives")) && !drives_.isEmpty()) {
    sidebar_->addSection(tr("Drives"));
    for (const auto &d : drives_) {
      sidebar_->addPlace(d.first, d.second, Kind::Root);
    }
  }
  if (st.flag(QStringLiteral("sidebar/system"))) {
    sidebar_->addSection(tr("System"));
    sidebar_->addPlace(tr("Root"), QStringLiteral("/"), Kind::Root);
    sidebar_->addPlace(QStringLiteral("etc"), QStringLiteral("/etc"), Kind::Config);
    const QString trash = QDir::homePath() + QStringLiteral("/.local/share/Trash/files");
    if (QFileInfo::exists(trash)) {
      sidebar_->addPlace(tr("Trash"), trash, Kind::Trash);
    }
  }
  if (active_ != nullptr) {
    sidebar_->setCurrentPath(active_->path());
  }
}

// Every sidebar place as a palette command ("Go to: /path").
void MainWindow::registerBookmarks() {
  const QString prefix = QStringLiteral("bm.");
  palette_->clearCommands(prefix);
  for (int i = 0; i < sidebar_->count(); ++i) {
    const QString p = sidebar_->item(i)->data(Qt::UserRole).toString();
    if (p.isEmpty() || p.startsWith(QLatin1String("udisks:"))) {
      continue; // section header, or a drive that is not mounted
    }
    const QString id = prefix + p;
    const QString title = tr("Go to: ") + p;
    palette_->registerCommand({id, title, tr("bookmark"), [this, p] {
                                 active_->setPath(p);
                                 active_->focusView();
                               }});
  }
}

// ---------- Layout: responsive behavior ----------

MainWindow::Layout MainWindow::layoutFor(int w, bool userPreview, bool userSidebar) {
  using namespace mango::theme::metrics;
  return {userPreview && w >= bpHidePreview, userSidebar, w < bpCollapseSidebar, w < bpCompactColumns};
}

void MainWindow::applyLayout() {
  // In the zen mode the usual layout is computed as if the sidebar were switched off (it floats over the list).
  const bool sidebar = userSidebar_;
  if (zen_) {
    userSidebar_ = false;
  }
  applyLayoutBase();
  userSidebar_ = sidebar;
  applyZen();
}

void MainWindow::applyLayoutBase() {
  const Layout l = layoutFor(width(), userPreview_, userSidebar_);
  const bool wasHidden = preview_->isHidden();
  preview_->setVisible(l.preview);
  if (l.preview && wasHidden) {
    preview_->showPath(active_->currentFile());
    // The width of the splitter is only known after the layout pass.
    QTimer::singleShot(0, this, [this] { fitPreview(root_, preview_); });
  }
  if (!sidebar_->property("sliding").toBool()) {
    sidebar_->setVisible(l.sidebarVisible);
  }
  sidebar_->setCollapsed(l.sidebarCollapsed);
  compact_ = l.compactCols;
  for (FileSystemPane *p : allPanes()) {
    p->setCompact(compact_);
  }
}

void MainWindow::resizeEvent(QResizeEvent *e) {
  QMainWindow::resizeEvent(e);
  applyLayout();
  // root_->width() is stale until the layout pass: recompute the preview width on the next loop turn.
  QTimer::singleShot(0, this, [this] { fitPreview(root_, preview_); });
}

void MainWindow::setActivePane(FileSystemPane *pane) {
  active_ = pane;
  updateActiveMarks();
  sidebar_->setCurrentPath(pane->path());
  if (plugins_ != nullptr) {
    plugins_->folderChanged(pane->path()); // the plugins follow the active pane
  }
  statusBar()->showMessage(pane->summary());
}

// In dual mode the active pane is highlighted.
void MainWindow::updateActiveMarks() {
  const bool dual = areaR_->isVisible();
  for (FileSystemPane *p : allPanes()) {
    p->setActive(dual && p == active_);
  }
}

void MainWindow::toggleDual() {
  areaR_->setVisible(!areaR_->isVisible());
  if (areaR_->isVisible()) {
    areaR_->current()->setPath(areaL_->current()->path());
    panes_->setSizes({1, 1}); // 50/50
    areaR_->current()->focusView();
  } else {
    setActivePane(areaL_->current());
    areaL_->current()->focusView();
  }
  updateActiveMarks();
}

// ---------- Command palette ----------

void MainWindow::setupCommands() {
  const auto reg = [this](const QString &id, const QString &title, const QString &hint, std::function<void()> fn) {
    palette_->registerCommand({id, title, hint, std::move(fn)});
  };
  reg(QStringLiteral("view.dual"), tr("Toggle dual pane"), keymap::hint(QStringLiteral("dual")),
      [this] { toggleDual(); });
  reg(QStringLiteral("view.refresh"), tr("Refresh folder"), keymap::hint(QStringLiteral("refresh")),
      [this] { active_->reload(); });
  reg(QStringLiteral("view.grid"), tr("Toggle grid/list view"), keymap::hint(QStringLiteral("toggleGrid")),
      [this] { Settings::instance().set(QStringLiteral("view/grid"), !grid_); });
  reg(QStringLiteral("view.preview"), tr("Toggle preview"), QString(),
      [this] { Settings::instance().set(QStringLiteral("view/preview"), !userPreview_); });
  reg(QStringLiteral("view.sidebar"), tr("Toggle sidebar"), keymap::hint(QStringLiteral("sidebar")),
      [this] { Settings::instance().set(QStringLiteral("view/sidebar"), !userSidebar_); });
  reg(QStringLiteral("view.focusSidebar"), tr("Focus sidebar"), keymap::hint(QStringLiteral("focusSidebar")), [this] {
    Settings::instance().set(QStringLiteral("view/sidebar"), true);
    sidebar_->focusSidebar();
  });
  // Individual commands "Theme: <name>" have the id prefix theme.; this one cycles through them.
  reg(QStringLiteral("view.nexttheme"), tr("Switch theme"), keymap::hint(QStringLiteral("toggleTheme")),
      [this] { cycleTheme(); });
  reg(QStringLiteral("view.zen"), tr("Toggle zen mode"), keymap::hint(QStringLiteral("zen")),
      [this] { Settings::instance().set(QStringLiteral("view/zen"), !zen_); });
  reg(QStringLiteral("view.vim"), tr("Toggle vim mode"), keymap::hint(QStringLiteral("toggleVim")),
    [this] { toggleVim(); });
  reg(QStringLiteral("app.settings"), tr("Settings"), keymap::hint(QStringLiteral("settings")),
    [this] { openSettings(); });
  reg(QStringLiteral("nav.up"), tr("Go to parent directory"), keymap::hint(QStringLiteral("up")),
      [this] { active_->goUp(); });
  reg(QStringLiteral("nav.back"), tr("Back"), keymap::hint(QStringLiteral("back")), [this] { goBack(); });
  reg(QStringLiteral("nav.forward"), tr("Forward"), keymap::hint(QStringLiteral("forward")),
      [this] { goForward(); });
  reg(QStringLiteral("nav.bookmark"), tr("Toggle bookmark"), keymap::hint(QStringLiteral("bookmark")),
      [this] { toggleBookmark(); });
  reg(QStringLiteral("nav.filter"), tr("Search in this folder"), QStringLiteral("/"),
      [this] { active_->startFilter(); });
  reg(QStringLiteral("tab.new"), tr("New tab"), keymap::hint(QStringLiteral("newTab")), [this] { newTab(); });
  reg(QStringLiteral("tab.close"), tr("Close tab"), keymap::hint(QStringLiteral("closeTab")),
      [this] { closeTab(); });
  reg(QStringLiteral("tab.reopen"), tr("Reopen closed tab"), keymap::hint(QStringLiteral("reopenTab")),
      [this] { reopenTab(); });
  reg(QStringLiteral("tab.next"), tr("Next tab"), keymap::hint(QStringLiteral("nextTab")), [this] { cycleTab(1); });
  reg(QStringLiteral("tab.prev"), tr("Previous tab"), keymap::hint(QStringLiteral("prevTab")),
      [this] { cycleTab(-1); });
  reg(QStringLiteral("file.copy"), tr("Copy"), QStringLiteral("Ctrl+C"), [this] { copySelection(false); });
  reg(QStringLiteral("file.cut"), tr("Cut"), QStringLiteral("Ctrl+X"), [this] { copySelection(true); });
  reg(QStringLiteral("file.paste"), tr("Paste"), QStringLiteral("Ctrl+V"), [this] { pasteClipboard(); });
  reg(QStringLiteral("file.pastelink"), tr("Paste as symlinks"), QString(), [this] { pasteAsSymlinks(); });
  reg(QStringLiteral("file.rename"), tr("Rename"), QStringLiteral("F2"), [this] { active_->renameCurrent(); });
  reg(QStringLiteral("file.newfolder"), tr("New folder"), QStringLiteral("Ctrl+Shift+N"),
      [this] { active_->newFolder(); });
  reg(QStringLiteral("file.newfile"), tr("New file"), QStringLiteral("Ctrl+N"), [this] { active_->newFile(); });
  reg(QStringLiteral("file.selectall"), tr("Select all"), QStringLiteral("Ctrl+A"),
      [this] { active_->selectAllItems(); });
  reg(QStringLiteral("file.terminal"), tr("Open terminal here"), QStringLiteral("F4"),
      [this] { openTerminal(active_->path()); });
  reg(QStringLiteral("file.trash"), tr("Move to trash"), QStringLiteral("Del"), [this] { deleteSelection(false); });
  reg(QStringLiteral("file.delete"), tr("Delete permanently"), QStringLiteral("Shift+Del"),
      [this] { deleteSelection(true); });
}

// ---------- The trash ----------

void MainWindow::restoreFromTrash() {
  const QStringList items = active_->selectedPaths();
  if (items.isEmpty() || !mango::fileops::isTrashRoot(active_->path())) {
    return;
  }
  runInstant(tr("Restoring…"), tr("Restored: %1"), [items] { return mango::fileops::restoreFromTrash(items); });
}

void MainWindow::emptyTrash() {
  banner_->ask(tr("Empty the trash? Everything in it will be deleted permanently."), tr("Empty trash"), [this] {
    runInstant(tr("Emptying the trash…"), tr("Deleted: %1"), [] { return mango::fileops::emptyTrash(); });
  });
}

// ---------- Zen mode ----------

// Everything except the file list is hidden; the parts come back at the edges of the window (see zenPoll()).
void MainWindow::setZen(bool on) {
  if (zen_ == on) {
    return;
  }
  if (on || !isVisible() || !mango::anim::zen()) {
    setZenNow(on);
    return;
  }
  if (zenLeaving_) {
    return;
  }
  // Switching off: the panels slide back to their places first, then the mode is left.
  zenLeaving_ = true;
  zenTrans_ = true;
  zenShown_[0] = zenShown_[1] = true;
  applyZen();
  QTimer::singleShot(mango::anim::scaled(260) + 40, this, [this] {
    if (zen_ && zenLeaving_) {
      setZenNow(false);
    }
  });
}

void MainWindow::setZenNow(bool on) {
  zen_ = on;
  zenLeaving_ = false;
  zenTrans_ = false;
  for (QVariantAnimation *a : zenAnim_) {
    if (a != nullptr) {
      a->stop();
    }
  }
  // Switching the mode on: the panels start where they are and slide out of the way.
  const bool animateIn = on && isVisible() && mango::anim::zen();
  zenT_[0] = zenT_[1] = animateIn ? 1.0 : 0.0;
  zenTrans_ = animateIn;
  if (animateIn) {
    QTimer::singleShot(mango::anim::scaled(200) + 40, this, [this] { zenEndTrans(); });
  }
  if (on) {
    if (sidebar_->width() > 40) {
      zenSideW_ = sidebar_->width();
    }
    // The sidebar floats over the list: it leaves the layout, so it does not take any room.
    sidebarHome_ = sidebar_->parentWidget();
    if (sidebarHome_ != nullptr && sidebarHome_->layout() != nullptr) {
      sidebarHome_->layout()->removeWidget(sidebar_);
    }
    sidebar_->setParent(centralWidget());
    for (int i = 0; i < 4; ++i) {
      zenShown_[i] = false;
      zenTicks_[i] = 0;
    }
    if (zenTimer_ == nullptr) {
      zenTimer_ = new QTimer(this);
      zenTimer_->setInterval(60);
      connect(zenTimer_, &QTimer::timeout, this, &MainWindow::zenPoll);
    }
    zenTimer_->start();
    if (isVisible()) { // not at the start of the program: only when the mode is switched on
      banner_->showInfo(tr("Zen mode: move the mouse to the top or left edge of the window to show the panels"), 3500);
    }
  } else {
    if (zenTimer_ != nullptr) {
      zenTimer_->stop();
    }
    zenSetGap(0);
    for (TabbedPane *a : {areaL_, areaR_}) {
      a->setBarHidden(false);
    }
    for (FileSystemPane *p : allPanes()) {
      p->setAddressFloating(false);
      p->setAddressReveal(1.0);
    }
    statusBar()->show();
    if (zenSlide_ != nullptr) {
      zenSlide_->hide();
    }
    if (sidebarHome_ != nullptr) {
      sidebar_->setParent(sidebarHome_);
      if (auto *box = qobject_cast<QBoxLayout *>(sidebarHome_->layout())) {
        box->insertWidget(0, sidebar_);
      }
    }
  }
  applyLayout();
}

// Puts the parts of the window into the state that zenShown_ says. Called after the usual layout.
void MainWindow::applyZen() {
  if (!zen_) {
    return;
  }
  zenGo(0, zenShown_[0] && userSidebar_); // the sidebar, at the left edge
  zenGo(1, zenShown_[1]);                 // the tabs and the address bars, at the top edge
  zenApply();
  if (sidebar_->isVisible()) {
    QTimer::singleShot(0, this, [this] { placeZenSidebar(); }); // again after the layout has caught up
  }
}

// Moves one of the two zen parts towards "shown" or "hidden": smoothly, or at once if the animations are off.
void MainWindow::zenGo(int part, bool on) {
  const double target = on ? 1.0 : 0.0;
  const bool running = zenAnim_[part] != nullptr && zenAnim_[part]->state() == QAbstractAnimation::Running;
  if (qFuzzyCompare(zenT_[part] + 1.0, target + 1.0) && !running) {
    return;
  }
  if (running && qFuzzyCompare(zenAnim_[part]->endValue().toDouble() + 1.0, target + 1.0)) {
    return; // already on its way there
  }
  if (zenAnim_[part] != nullptr) {
    zenAnim_[part]->stop();
  }
  if (!mango::anim::zen()) {
    zenT_[part] = target;
    zenApply();
    return;
  }
  if (zenAnim_[part] == nullptr) {
    zenAnim_[part] = new QVariantAnimation(this);
    connect(zenAnim_[part], &QVariantAnimation::valueChanged, this, [this, part](const QVariant &v) {
      QElapsedTimer work;
      work.start();
      zenT_[part] = v.toDouble();
      zenApply();
      zenFrame(part, work.nsecsElapsed());
    });
    connect(zenAnim_[part], &QAbstractAnimation::finished, this, [this, part] { zenFramesEnd(part, this); });
  }
  QVariantAnimation *a = zenAnim_[part];
  // An animation that has run reports a value as soon as its values are changed: that moved the sidebar
  // to the end of the way before the slide began. So nothing is reported until it starts.
  a->blockSignals(true);
  a->setStartValue(zenT_[part]);
  a->setEndValue(target);
  a->setEasingCurve(on ? QEasingCurve::OutCubic : QEasingCurve::InCubic);
  // The time is proportional to the way that is left: a part that was on its way back does not start from zero.
  // Proportional to the way that is left, but never so short that the slide turns into a jump of 3-4 frames.
  const int ms = std::max(mango::anim::scaled(120),
                          qRound(mango::anim::scaled(on ? 260 : 200) * std::abs(target - zenT_[part])));
  a->setDuration(ms);
  if (zenTraceOn()) {
    qInfo().noquote() << QStringLiteral("[zen] go %1 %2: from %3 to %4, %5 ms")
                             .arg(part == 0 ? QStringLiteral("sidebar") : QStringLiteral("top"),
                                  on ? QStringLiteral("in") : QStringLiteral("out"))
                             .arg(zenT_[part], 0, 'f', 2)
                             .arg(target, 0, 'f', 0)
                             .arg(ms);
  }
  a->blockSignals(false);
  a->start();
}

// Puts the sidebar, the tab bars and the address bars into the state of zenT_.
void MainWindow::zenApply() {
  if (!zen_) {
    return;
  }
  for (TabbedPane *a : {areaL_, areaR_}) {
    a->setBarHidden(true);
    a->setBarReveal(zenT_[1]);
  }
  for (FileSystemPane *p : allPanes()) {
    p->setAddressFloating(!zenTrans_); // it floats over the list; during the slide it takes room, so the list follows
    p->setAddressReveal(zenT_[1]);
  }
  zenSetGap(zenTrans_ && userSidebar_ ? qRound(zenSideW_ * zenT_[0]) : 0);
  zenSideFrame();
}

// While the panels slide, the sidebar leaves a gap of its width in the layout: the list grows and shrinks with it.
void MainWindow::zenSetGap(int w) {
  auto *box = sidebarHome_ != nullptr ? qobject_cast<QBoxLayout *>(sidebarHome_->layout()) : nullptr;
  if (box == nullptr) {
    return;
  }
  if (w <= 0) {
    if (zenGap_ != nullptr && box->indexOf(zenGap_) >= 0) {
      box->removeWidget(zenGap_);
      zenGap_->hide();
    }
    return;
  }
  if (zenGap_ == nullptr) {
    zenGap_ = new QWidget(sidebarHome_);
    zenGap_->setAttribute(Qt::WA_TransparentForMouseEvents);
    zenGap_->setStyleSheet(QStringLiteral("background:transparent;"));
  }
  if (box->indexOf(zenGap_) < 0) {
    box->insertWidget(0, zenGap_);
  }
  zenGap_->setFixedWidth(w);
  zenGap_->show();
}

// The slide into the zen mode is over: from now on the panels float over the list.
void MainWindow::zenEndTrans() {
  if (!zenTrans_ || !zen_ || zenLeaving_) {
    return;
  }
  zenTrans_ = false;
  zenApply();
}

QRect MainWindow::zenSideRect(double t) const {
  const QRect home = sidebarHome_ != nullptr ? sidebarHome_->geometry() : QRect(8, 8, zenSideW_, height() - 16);
  if (zenTrans_ && sidebarHome_ != nullptr) {
    // While the panels slide, the list moves: the sidebar keeps the place it has in the normal layout.
    const QRect cr = sidebarHome_->contentsRect();
    const QPoint tl = sidebarHome_->mapTo(centralWidget(), cr.topLeft());
    return QRect(tl.x() - qRound((1.0 - t) * (zenSideW_ + 12)), tl.y(), zenSideW_, cr.height());
  }
  int top = home.top();
  if (active_ != nullptr) {
    top = std::max(top, active_->mapTo(centralWidget(), QPoint(0, active_->topInset())).y());
  }
  const int w = sidebar_->minimumWidth() > 0 ? sidebar_->minimumWidth() : zenSideW_;
  const int x = home.left() - qRound((1.0 - t) * (w + 12)); // it slides in from beyond the left edge of the window
  return QRect(x, top, w, std::max(60, home.bottom() - top + 1));
}

// The sidebar that is fully out.
void MainWindow::placeZenSidebar() {
  if (!zen_ || !sidebar_->isVisible()) {
    return;
  }
  sidebar_->setGeometry(zenSideRect(1.0));
  sidebar_->raise();
}

// One frame of the sidebar: hidden, fully out (the real widget) or on its way (a picture of it).
void MainWindow::zenSideFrame() {
  const double t = zenT_[0];
  if (t <= 0.0 || !userSidebar_) {
    sidebar_->hide();
    if (zenSlide_ != nullptr) {
      zenSlide_->hide();
    }
    return;
  }
  if (t >= 1.0) {
    if (zenSlide_ != nullptr) {
      zenSlide_->hide();
    }
    sidebar_->setVisible(true);
    placeZenSidebar();
    return;
  }
  if (zenSlide_ == nullptr) {
    zenSlide_ = new QLabel(centralWidget());
    zenSlide_->setAttribute(Qt::WA_TransparentForMouseEvents);
    zenSlide_->setStyleSheet(QStringLiteral("background:transparent;"));
  }
  if (!zenSlide_->isVisible()) { // the movement begins: take the picture of the sidebar as it looks when it is out
    const QRect full = zenSideRect(1.0);
    sidebar_->setGeometry(full);
    // render() without the window background: grab() would paint the parents under the sidebar, with square corners
    const qreal dpr = sidebar_->devicePixelRatioF();
    QPixmap pic(full.size() * dpr);
    pic.setDevicePixelRatio(dpr);
    pic.fill(Qt::transparent);
    sidebar_->render(&pic, QPoint(), QRegion(), QWidget::DrawChildren);
    zenSlide_->setPixmap(pic);
    zenSlide_->resize(full.size());
  }
  sidebar_->hide();
  zenSlide_->move(zenSideRect(t).topLeft());
  zenSlide_->show();
  zenSlide_->raise();
}

// A tab was opened or switched: the top part shows for a moment, so that the change can be seen.
void MainWindow::zenFlash() {
  if (!zen_) {
    return;
  }
  zenHold_ = 33; // about two seconds
  zenShown_[1] = true;
  zenTicks_[1] = std::max(zenTicks_[1], 1);
  applyZen();
}

// Called every 60 ms in the zen mode: which edge of the window is the mouse at. A part appears after a short
// stay at its edge and goes away a little after the mouse has left it.
void MainWindow::zenPoll() {
  if (!zen_ || zenLeaving_ || zenTrans_ || !isVisible() || QApplication::activePopupWidget() != nullptr) {
    return; // a menu is open: everything stays as it is
  }
  // A path is being typed (Ctrl+L): the address bar is wanted at once and must not go away under the cursor.
  bool editing = false;
  for (FileSystemPane *p : allPanes()) {
    if (p->addressEditing()) {
      editing = true;
    }
  }
  if (editing && zenT_[1] < 1.0) {
    if (zenAnim_[1] != nullptr) {
      zenAnim_[1]->stop();
    }
    zenT_[1] = 1.0;
    zenShown_[1] = true;
    zenTicks_[1] = std::max(zenTicks_[1], 1);
    zenApply();
  }
  // A tab that has just been opened comes with its address bar: hide it too.
  for (FileSystemPane *p : allPanes()) {
    p->setAddressFloating(true);
    p->setAddressReveal(zenT_[1]);
  }
  const QPoint pos = mapFromGlobal(QCursor::pos());
  const bool inside = isActiveWindow() && rect().contains(pos);
  const bool pressed = QGuiApplication::mouseButtons() != Qt::NoButton; // may be a drag of files to the sidebar
  constexpr int kEdge = 5;

  bool want[2] = {false, false}; // the sidebar (left edge), the tabs and the address bars (top edge)
  if (inside) {
    const QRect side(sidebar_->mapTo(this, QPoint(0, 0)), sidebar_->size());
    want[0] = userSidebar_ && (pos.x() <= kEdge || (zenShown_[0] && side.adjusted(0, 0, 28, 0).contains(pos)));
    want[1] = pos.y() <= kEdge || (zenShown_[1] && pos.y() <= 110);
  }
  // The keyboard is in the sidebar ("Focus the sidebar"): it stays.
  const QWidget *fw = QApplication::focusWidget();
  if (fw != nullptr && (fw == sidebar_ || sidebar_->isAncestorOf(fw))) {
    want[0] = true;
  }
  if (editing || zenHold_ > 0) {
    want[1] = true;
  }
  if (zenHold_ > 0) {
    --zenHold_;
  }

  bool changed = false;
  for (int i = 0; i < 2; ++i) {
    if (want[i]) {
      zenTicks_[i] = std::min(std::max(zenTicks_[i], 0) + 1, 1000);
      if (!zenShown_[i] && zenTicks_[i] >= (pressed ? 6 : 3)) {
        zenShown_[i] = true;
        changed = true;
      }
    } else {
      zenTicks_[i] = std::max(std::min(zenTicks_[i], 0) - 1, -1000);
      if (zenShown_[i] && zenTicks_[i] <= -8 && !pressed) {
        zenShown_[i] = false;
        changed = true;
      }
    }
  }
  if (changed) {
    applyZen();
  }
}

void MainWindow::convertImages(const QStringList &paths) {
  const QStringList images = mango::imageconv::images(paths);
  if (images.isEmpty() || mango::imageconv::formats().isEmpty()) {
    banner_->showInfo(tr("No images to convert"), 2500);
    return;
  }
  auto *panel = new ImagePanel(images, centralWidget());
  connect(panel, &ImagePanel::requested, this, [this, images](const QString &id, int quality, bool keepMeta) {
    mango::imageconv::enqueue(queue_, images, id, quality, keepMeta);
  });
  connect(panel, &ImagePanel::closed, this, [this] {
    if (active_ != nullptr) {
      active_->focusView();
    }
  });
}
