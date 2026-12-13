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
#include <QClipboard>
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
#include "Settings.hpp"
#include "Anim.hpp"
#include "Language.hpp"
#include "StartupTrace.hpp"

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
  menu.setStyleSheet(QStringLiteral("QMenu{background:%1;border:1px solid %2;border-radius:10px;padding:5px;}"
                                    "QMenu::item{padding:6px 22px 6px 12px;border-radius:6px;color:%3;}"
                                    "QMenu::item:selected{background:%2;}"
                                    "QMenu::item:disabled{color:%4;}"
                                    "QMenu::separator{height:1px;background:%2;margin:5px 8px;}")
                         .arg(surface.name(), elevated.name(), text.name(), textDim.name()));
}

  // Mouse side buttons: the lists accept the click themselves and it never reaches the window,
  // so the application sees it first.
  class MouseNav : public QObject {
  public:
    MouseNav(QObject *parent, std::function<bool(QWidget *, bool)> go) : QObject(parent), go_(std::move(go)) {}

  protected:
    bool eventFilter(QObject *o, QEvent *e) override {
      if (e->type() != QEvent::MouseButtonPress) {
        return false;
      }
      const auto *me = static_cast<QMouseEvent *>(e);
      if (me->button() != Qt::BackButton && me->button() != Qt::ForwardButton) {
        return false;
      }
      auto *w = qobject_cast<QWidget *>(o);
      return w != nullptr && go_(w, me->button() == Qt::ForwardButton);
    }

  private:
    std::function<bool(QWidget *, bool)> go_;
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
    p.drawPixmap(rect(), snap_);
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
    p.drawPixmap(rect(), snap_);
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
  });
  drivesTimer_ = new QTimer(this);
  drivesTimer_->setInterval(Settings::instance().number(QStringLiteral("drives/interval")) * 1000);
  connect(drivesTimer_, &QTimer::timeout, this, &MainWindow::refreshDrives);
  drivesTimer_->start();
  connect(&Settings::instance(), &Settings::changed, this, &MainWindow::onSettingChanged);
  refreshDrives();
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
    sidebar_->focusSidebar();
  });
  bind(QStringLiteral("bookmark"), [this] { toggleBookmark(); });
  bind(QStringLiteral("toggleTheme"), [this] { cycleTheme(); });
  bind(QStringLiteral("toggleVim"), [this] { toggleVim(); });
  bind(QStringLiteral("settings"), [this] { openSettings(); });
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
  } else if (key == QLatin1String("view/sidebar")) {
    userSidebar_ = st.flag(key);
    applyLayout();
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
  connect(p, &FileSystemPane::vimStateChanged, this, [this](const QString &t) { vimChip_->setText(t); });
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
void MainWindow::toggleBookmark() {
  const QString dir = active_->path();
  const QString name = QFileInfo(dir).fileName().isEmpty() ? dir : QFileInfo(dir).fileName();
  if (bookmarks_.contains(dir)) {
    bookmarks_.removeAll(dir);
    banner_->showInfo(tr("Bookmark removed: %1").arg(name), 2000);
  } else {
    bookmarks_.append(dir);
    banner_->showInfo(tr("Bookmark added: %1").arg(name), 2000);
  }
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
    return;
  }
  drivesWatcher_.setFuture(QtConcurrent::run(listDrives));
}

void MainWindow::rebuildSidebar() {
  using mango::icons::Kind;
  sidebar_->clear();
  sidebar_->addSection(tr("Places"));
  const auto place = [this](QStandardPaths::StandardLocation loc, const QString &label, Kind kind) {
    const QString p = QStandardPaths::writableLocation(loc);
    if (!p.isEmpty() && QFileInfo::exists(p)) {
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
  if (!shownBookmarks.isEmpty()) {
    sidebar_->addSection(tr("Bookmarks"));
    for (const QString &b : std::as_const(shownBookmarks)) {
      const QString name = QFileInfo(b).fileName();
      sidebar_->addPlace(name.isEmpty() ? b : name, b, Kind::Folder);
    }
  }
  if (!drives_.isEmpty()) {
    sidebar_->addSection(tr("Drives"));
    for (const auto &d : drives_) {
      sidebar_->addPlace(d.first, d.second, Kind::Root);
    }
  }
  sidebar_->addSection(tr("System"));
  sidebar_->addPlace(tr("Root"), QStringLiteral("/"), Kind::Root);
  sidebar_->addPlace(QStringLiteral("etc"), QStringLiteral("/etc"), Kind::Config);
  const QString trash = QDir::homePath() + QStringLiteral("/.local/share/Trash/files");
  if (QFileInfo::exists(trash)) {
    sidebar_->addPlace(tr("Trash"), trash, Kind::Trash);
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
    if (p.isEmpty()) {
      continue; // section header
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
  const Layout l = layoutFor(width(), userPreview_, userSidebar_);
  const bool wasHidden = preview_->isHidden();
  preview_->setVisible(l.preview);
  if (l.preview && wasHidden) {
    preview_->showPath(active_->currentFile());
    // The width of the splitter is only known after the layout pass.
    QTimer::singleShot(0, this, [this] { fitPreview(root_, preview_); });
  }
  sidebar_->setVisible(l.sidebarVisible);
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
  reg(QStringLiteral("view.grid"), tr("Toggle grid/list view"), QString(),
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
  reg(QStringLiteral("view.vim"), tr("Toggle vim mode"), keymap::hint(QStringLiteral("toggleVim")),
    [this] { toggleVim(); });
  reg(QStringLiteral("app.settings"), tr("Settings"), keymap::hint(QStringLiteral("settings")),
    [this] { openSettings(); });
  reg(QStringLiteral("nav.up"), tr("Go to parent directory"), keymap::hint(QStringLiteral("up")),
      [this] { active_->goUp(); });
  reg(QStringLiteral("nav.back"), tr("Back"), keymap::hint(QStringLiteral("back")), [this] { goBack(); });
  reg(QStringLiteral("nav.forward"), tr("Forward"), keymap::hint(QStringLiteral("forward")),
      [this] { goForward(); });
  reg(QStringLiteral("nav.bookmark"), tr("Toggle bookmark for this folder"), keymap::hint(QStringLiteral("bookmark")),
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
