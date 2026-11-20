#include "MainWindow.hpp"
#include "Banner.hpp"
#include "CommandPalette.hpp"
#include "FileSystemPane.hpp"
#include "Keymap.hpp"
#include "OperationQueue.hpp"
#include "OperationsPanel.hpp"
#include "PreviewPanel.hpp"
#include "Sidebar.hpp"
#include "TabbedPane.hpp"
#include "Theme.hpp"
#include <QClipboard>
#include <QDir>
#include <QFileInfo>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QMenu>
#include <QMimeData>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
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

namespace {
// Выполняется в пуле потоков: QStorageInfo делает statvfs, а на зависшем
// сетевом монтировании это может блокировать, поэтому не в GUI-потоке.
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
    // Только реальные блочные устройства (ext4, btrfs, ntfs3, fuseblk, vfat...).
    const QString dev = QString::fromUtf8(v.device());
    if (!dev.startsWith(QLatin1String("/dev/")) || dev.startsWith(QLatin1String("/dev/loop")) ||
        dev.startsWith(QLatin1String("/dev/zram"))) {
      continue;
    }
    const QString root = v.rootPath();
    if (root == QLatin1String("/")) {
      continue; // корень уже есть в секции «Система»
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

// Ширина превью: ~20% области контента, но 240..420 px. Пока пользователь не
// потянул разделитель мышью (свойство userSized), пересчитывается при каждом ресайзе;
// весь остальной прирост ширины достаётся основной панели.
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

// Единый вид контекстных меню: скруглённые углы, цвета темы (читаются в момент показа).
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

// Анимация смены темы: поверх окна лежит снимок старого вида, а новый вид проступает сквозь него.
// Стиль берётся у новой темы (поле reveal): круг из угла с названием темы, «матрица» из точек
// или вертикальная развёртка.
class ThemeReveal : public QWidget {
public:
  ThemeReveal(QWidget *host, const QPixmap &snap, const QPoint &origin)
      : QWidget(host), snap_(snap), origin_(origin) {
    setAttribute(Qt::WA_TransparentForMouseEvents);
    // Глобальный QSS красит фон всем QWidget: без этого дыра показывала бы цвет фона, а не интерфейс.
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

  // Вызывается после применения темы: стиль анимации задаёт уже новая тема.
  void start() {
    using mango::theme::RevealStyle;
    style_ = mango::theme::revealStyle;
    switch (style_) {
    case RevealStyle::Wipe:
      anim_->setEndValue(static_cast<double>(width()));
      anim_->setDuration(650);
      break;
    case RevealStyle::Dots:
      anim_->setEndValue(maxR_ + kBand + 4.0);
      anim_->setDuration(950);
      break;
    default:
      anim_->setEndValue(maxR_ + 4.0);
      anim_->setDuration(700);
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
  static constexpr double kBand = 160.0; // ширина кромки из точек
  static constexpr int kCell = 12;       // шаг матрицы точек

  // Старый вид остаётся только снаружи круга радиуса progress_.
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

  // Матрица точек: на кромке волны точки уменьшаются от полного размера (снаружи) до нуля (внутри).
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
        const double s = (d - inner) / kBand; // 0 — внутренняя кромка, 1 — внешняя
        const double rr = kCell * 0.5 * s;
        p.drawEllipse(c, rr, rr);
      }
    }
  }

  // Старый вид уходит вправо: слева уже новая тема, граница отмечена акцентной линией.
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
  double progress_ = 0.0; // радиус волны (круг, точки) или позиция границы по X (развёртка)
};
} // namespace

MainWindow::MainWindow() {
  setStyleSheet(mango::theme::styleSheet()); // квалифицировано: иначе это QWidget::styleSheet()
  resize(1200, 720);
  loadStore(); // закладки и недавние нужны уже при первой сборке сайдбара

  sidebar_ = new Sidebar;

  // Две области с вкладками; каждая новая вкладка проходит через wirePane().
  const auto wire = [this](FileSystemPane *p) { wirePane(p); };
  areaL_ = new TabbedPane(wire);
  areaR_ = new TabbedPane(wire);
  active_ = areaL_->addTab(QString());
  areaR_->addTab(QString());
  areaR_->hide();
  rebuildSidebar();

  for (TabbedPane *a : {areaL_, areaR_}) {
    // Вкладка переключилась: если это активная область (или активная вкладка закрыта) — следуем за ней.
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

  connect(sidebar_, &Sidebar::pathRequested, this, [this](const QString &p) {
    active_->setPath(p);
    active_->focusView();
  });
  // Файлы, брошенные на место, закладку или диск в сайдбаре.
  connect(sidebar_, &Sidebar::filesDropped, this, &MainWindow::handleDrop);

  // Контекстное меню сайдбара (правый клик по месту, закладке или диску).
  sidebar_->setContextMenuPolicy(Qt::CustomContextMenu);
  connect(sidebar_, &QWidget::customContextMenuRequested, this, [this](const QPoint &pos) {
    const QPoint vp = sidebar_->viewport()->mapFrom(sidebar_, pos);
    QListWidgetItem *it = sidebar_->itemAt(vp);
    if (it == nullptr) {
      return;
    }
    const QString path = it->data(Qt::UserRole).toString();
    if (path.isEmpty()) {
      return; // заголовок секции
    }
    QMenu menu(this);
    styleMenu(menu);
    menu.addAction(tr("Открыть"), this, [this, path] {
      active_->setPath(path);
      active_->focusView();
    });
    menu.addAction(tr("Открыть в новой вкладке"), this, [this, path] {
      TabbedPane *a = areaOf(active_);
      (a != nullptr ? a : areaL_)->addTab(path);
    });
    menu.addAction(tr("Открыть в другой панели"), this, [this, path] {
      TabbedPane *from = areaOf(active_);
      if (!areaR_->isVisible()) {
        toggleDual();
      }
      TabbedPane *other = (from == areaR_) ? areaL_ : areaR_;
      other->current()->setPath(path);
      other->current()->focusView();
    });
    menu.addSeparator();
    menu.addAction(tr("Копировать путь"), this, [this, path] {
      QGuiApplication::clipboard()->setText(path);
      banner_->showInfo(tr("Путь скопирован"), 2000);
    });
    if (bookmarks_.contains(path)) {
      menu.addAction(tr("Убрать из закладок"), this, [this, path] {
        bookmarks_.removeAll(path);
        saveStore();
        rebuildSidebar();
        registerBookmarks();
        banner_->showInfo(tr("Закладка удалена"), 2000);
      });
    }
    menu.exec(sidebar_->viewport()->mapToGlobal(vp));
  });

  // Сайдбар вне сплиттера: иначе fixedWidth оставляет пустую полосу.
  // Превью держит свою ширину (stretch 0), весь прирост окна уходит основной панели (stretch 1).
  root_ = new QSplitter;
  root_->addWidget(panes_);
  root_->addWidget(preview_);
  root_->setStretchFactor(0, 1);
  root_->setStretchFactor(1, 0);
  root_->setChildrenCollapsible(false);
  root_->setHandleWidth(6);
  // splitterMoved испускается только при перетаскивании мышью, но не от setSizes().
  connect(root_, &QSplitter::splitterMoved, this, [this] { root_->setProperty("userSized", true); });

  // Очередь операций и её панель: между основной областью и статусной строкой.
  queue_ = new OperationQueue(this);
  ops_ = new OperationsPanel(queue_);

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

  // Название темы в правом нижнем углу: клик переключает на следующую тему.
  using mango::theme::ThemeManager;
  ThemeManager &tm = ThemeManager::instance();
  themeChip_ = new QPushButton(tm.current().name);
  themeChip_->setObjectName(QStringLiteral("ThemeChip"));
  themeChip_->setFlat(true);
  themeChip_->setFocusPolicy(Qt::NoFocus); // фокус остаётся в списке файлов
  themeChip_->setCursor(Qt::PointingHandCursor);
  themeChip_->setToolTip(tr("Тема · клик или %1 — следующая").arg(keymap::hint(QStringLiteral("toggleTheme"))));
  statusBar()->addPermanentWidget(themeChip_);
  connect(themeChip_, &QPushButton::clicked, this, [this] { cycleTheme(); });

  banner_ = new Banner(this, statusBar()->sizeHint().height() + 12);
  palette_ = new CommandPalette(this);
  setupCommands();
  registerBookmarks();
  rebuildRecents();
  rebuildThemeCommands();
  connect(&tm, &ThemeManager::changed, this, [this](const QString &name) {
    themeChip_->setText(name);
    rebuildThemeCommands(); // подпись «current» в палитре
  });
  connect(&tm, &ThemeManager::listChanged, this, [this] { rebuildThemeCommands(); });

  // Быстрые операции (корзина) идут мимо очереди: результат показываем баннером.
  connect(&opWatcher_, &QFutureWatcher<mango::fileops::OpResult>::finished, this, [this] {
    const mango::fileops::OpResult r = opWatcher_.result();
    QString msg = (r.ok == 0 && r.failed == 0) ? tr("Нечего делать") : opDoneText_.arg(r.ok);
    if (r.failed > 0) {
      msg += tr("  ·  Ошибок: %1 (%2)").arg(r.failed).arg(r.firstError);
    }
    banner_->showInfo(msg, r.failed > 0 ? 8000 : 3500);
  });

  // Диски: опрашиваем в фоне раз в 4 секунды, перестраиваем сайдбар при изменении.
  connect(&drivesWatcher_, &QFutureWatcher<DriveList>::finished, this, [this] {
    const DriveList d = drivesWatcher_.result();
    if (d != drives_) {
      drives_ = d;
      rebuildSidebar();
      registerBookmarks();
    }
  });
  drivesTimer_ = new QTimer(this);
  drivesTimer_->setInterval(4000);
  connect(drivesTimer_, &QTimer::timeout, this, &MainWindow::refreshDrives);
  drivesTimer_->start();
  refreshDrives();

  // Привязки читаются из ~/.config/ebony/ebony.conf, секция [keys]; пустое значение = не назначено.
  const auto bind = [this](const QString &action, auto fn) {
    const QKeySequence k = keymap::get(action);
    if (k.isEmpty()) {
      return;
    }
    auto *s = new QShortcut(k, this);
    s->setContext(Qt::ApplicationShortcut);
    connect(s, &QShortcut::activated, this, fn);
  };
  bind(QStringLiteral("palette"), [this] { palette_->openPalette(); });
  bind(QStringLiteral("dual"), [this] { toggleDual(); });
  bind(QStringLiteral("sidebar"), [this] {
    userSidebar_ = !userSidebar_;
    applyLayout();
  });
  bind(QStringLiteral("bookmark"), [this] { toggleBookmark(); });
  bind(QStringLiteral("toggleTheme"), [this] { cycleTheme(); });
  bind(QStringLiteral("up"), [this] { active_->goUp(); });
  bind(QStringLiteral("back"), [this] { goBack(); });
  bind(QStringLiteral("forward"), [this] { goForward(); });
  bind(QStringLiteral("panes"), [this] { // переключение между левой и правой областью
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

  setActivePane(areaL_->current());
  areaL_->current()->focusView();
  applyLayout();
  tm.refreshSyntax(); // подсветка превью создана уже после загрузки темы: выдаём ей палитру темы
}

// ---------- Темы ----------

// Смена темы: снимок окна -> применение новой темы под ним -> анимация «стирания» снимка
// из угла с названием темы. Повторное переключение во время анимации идёт без неё.
void MainWindow::switchTheme(const QString &name, bool animate) {
  using mango::theme::ThemeManager;
  ThemeManager &tm = ThemeManager::instance();
  if (name.compare(tm.current().name, Qt::CaseInsensitive) == 0) {
    return;
  }
  if (themeAnimating_) {
    animate = false;
  }
  ThemeReveal *reveal = nullptr;
  if (animate && isVisible()) {
    const QPixmap snap = grab();
    const QPoint origin = themeChip_->mapTo(this, themeChip_->rect().center());
    reveal = new ThemeReveal(this, snap, origin);
    reveal->show(); // накрываем окно снимком до применения темы, чтобы не было вспышки
    reveal->raise();
  }
  tm.apply(name);
  if (reveal != nullptr) {
    themeAnimating_ = true;
    connect(reveal, &QObject::destroyed, this, [this] { themeAnimating_ = false; });
    reveal->start(); // стиль анимации берётся у уже применённой темы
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

// Команды палитры «Theme: <имя>» для всех найденных тем (обновляются при изменении папки тем).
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

// ---------- Вкладки ----------

// Подключает сигналы новой вкладки. Вызывается TabbedPane для каждой созданной панели.
// Здесь нельзя обращаться к preview_/palette_/banner_: при первых вкладках они ещё не созданы,
// поэтому всё, что их использует, выполняется лениво — в обработчиках сигналов.
void MainWindow::wirePane(FileSystemPane *p) {
  connect(p, &FileSystemPane::activated, this, &MainWindow::setActivePane);
  connect(p, &FileSystemPane::pathChanged, this, [this, p](const QString &dir) {
    onPathChanged(p, dir);
    if (p == active_) {
      sidebar_->setCurrentPath(dir);
    }
  });
  connect(p, &FileSystemPane::summaryChanged, this, [this, p](const QString &s) {
    if (p == active_) {
      statusBar()->showMessage(s);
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
  connect(p, &FileSystemPane::dropRequested, this, &MainWindow::handleDrop); // Drag and Drop

  // Контекстное меню панели.
  connect(p, &FileSystemPane::openInNewTabRequested, this, [this, p](const QString &dir) {
    if (TabbedPane *a = areaOf(p)) {
      a->addTab(dir);
    }
  });
  connect(p, &FileSystemPane::openInOtherPaneRequested, this, [this, p](const QString &dir) {
    TabbedPane *from = areaOf(p);
    if (!areaR_->isVisible()) {
      toggleDual(); // включаем второй режим; правая область откроется на папке левой
    }
    TabbedPane *other = (from == areaR_) ? areaL_ : areaR_;
    other->current()->setPath(dir);
    other->current()->focusView();
  });
  connect(p, &FileSystemPane::bookmarkRequested, this, [this, p] {
    setActivePane(p); // закладка относится к папке той панели, где открыли меню
    toggleBookmark();
  });
  connect(p, &FileSystemPane::message, this, [this](const QString &text) { banner_->showInfo(text, 2000); });

  history_[p].cur = p->path(); // стартовая точка истории этой вкладки
  p->setCompact(compact_);     // новая вкладка наследует текущий режим отображения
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
  (a != nullptr ? a : areaL_)->addTab(active_->path()); // копия текущей папки
}

void MainWindow::closeTab() {
  TabbedPane *a = areaOf(active_);
  if (a != nullptr && !a->closeCurrent()) {
    banner_->showInfo(tr("Последнюю вкладку закрыть нельзя"), 2000);
  }
}

void MainWindow::reopenTab() {
  TabbedPane *a = areaOf(active_);
  if (a != nullptr && !a->reopenClosed()) {
    banner_->showInfo(tr("Нет закрытых вкладок"), 2000);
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

// ---------- Хранилище: закладки и недавние папки ----------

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

// ---------- Навигация: история, закладки, недавние ----------

// Вызывается при любой смене папки в любой вкладке.
void MainWindow::onPathChanged(FileSystemPane *pane, const QString &dir) {
  History &h = history_[pane];
  if (!navigating_ && h.cur != dir) {
    if (!h.cur.isEmpty()) {
      h.back.push_back(h.cur);
      if (h.back.size() > kMaxHistory) {
        h.back.removeFirst();
      }
    }
    h.fwd.clear(); // обычный переход обрывает ветку «вперёд», как в браузере
  }
  h.cur = dir;

  recents_.removeAll(dir);
  recents_.prepend(dir);
  while (recents_.size() > kMaxRecents) {
    recents_.removeLast();
  }
  saveStore();
  if (palette_ != nullptr) {
    rebuildRecents();
  }
}

void MainWindow::goBack() {
  History &h = history_[active_];
  while (!h.back.isEmpty() && !QFileInfo(h.back.last()).isDir()) {
    h.back.removeLast(); // папку удалили: пропускаем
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
  while (!h.fwd.isEmpty() && !QFileInfo(h.fwd.last()).isDir()) {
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

// Добавить текущую папку в закладки или убрать, если она уже там.
void MainWindow::toggleBookmark() {
  const QString dir = active_->path();
  const QString name = QFileInfo(dir).fileName().isEmpty() ? dir : QFileInfo(dir).fileName();
  if (bookmarks_.contains(dir)) {
    bookmarks_.removeAll(dir);
    banner_->showInfo(tr("Закладка удалена: %1").arg(name), 2000);
  } else {
    bookmarks_.append(dir);
    banner_->showInfo(tr("Закладка добавлена: %1").arg(name), 2000);
  }
  saveStore();
  rebuildSidebar();
  registerBookmarks();
}

// Недавние папки как команды палитры («Recent: /путь»).
void MainWindow::rebuildRecents() {
  const QString prefix = QStringLiteral("recent.");
  palette_->clearCommands(prefix);
  for (const QString &p : std::as_const(recents_)) {
    if (!QFileInfo(p).isDir()) {
      continue;
    }
    const QString id = prefix + p;
    const QString title = tr("Recent: ") + p;
    palette_->registerCommand({id, title, tr("recent"), [this, p] {
                                 active_->setPath(p);
                                 active_->focusView();
                               }});
  }
}

void MainWindow::mousePressEvent(QMouseEvent *e) {
  // Боковые кнопки мыши не обрабатываются списками и доходят сюда.
  if (e->button() == Qt::BackButton) {
    goBack();
  } else if (e->button() == Qt::ForwardButton) {
    goForward();
  } else {
    QMainWindow::mousePressEvent(e);
  }
}

// ---------- Файловые операции ----------

void MainWindow::copySelection(bool cut) {
  const QStringList paths = active_->selectedPaths();
  if (paths.isEmpty()) {
    return;
  }
  // Системный буфер: совместимо с Nautilus/Dolphin/Thunar.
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
  banner_->showInfo(cut ? tr("Вырезано: %1").arg(paths.size()) : tr("Скопировано в буфер: %1").arg(paths.size()),
                    2000);
}

// Локальные пути из буфера обмена; *cut = признак «вырезать». Пусто, если вставлять нечего.
QStringList MainWindow::clipboardPaths(bool *cut) const {
  QStringList paths;
  const QMimeData *md = QGuiApplication::clipboard()->mimeData();
  if (md == nullptr || !md->hasUrls()) {
    banner_->showInfo(tr("Буфер обмена пуст"), 2000);
    return paths;
  }
  for (const QUrl &u : md->urls()) {
    if (u.isLocalFile()) {
      paths << u.toLocalFile();
    }
  }
  if (paths.isEmpty()) {
    banner_->showInfo(tr("В буфере нет локальных файлов"), 2000);
  }
  *cut = QString::fromUtf8(md->data(kGnomeCopied)).startsWith(QLatin1String("cut"));
  return paths;
}

void MainWindow::pasteClipboard() {
  bool cut = false;
  const QStringList paths = clipboardPaths(&cut);
  if (paths.isEmpty()) {
    return;
  }
  queue_->enqueue(cut ? OperationQueue::Kind::Move : OperationQueue::Kind::Copy, paths, active_->path());
  if (cut) {
    QGuiApplication::clipboard()->clear(); // после переноса вставить повторно нельзя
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
  const QStringList paths = active_->selectedPaths();
  if (paths.isEmpty()) {
    return;
  }
  if (!permanent) {
    // В корзину обратимо и быстро: без подтверждения и без очереди.
    runInstant(tr("Перемещение в корзину…"), tr("В корзине: %1"),
               [paths] { return mango::fileops::moveToTrash(paths); });
    return;
  }
  const QString what = paths.size() == 1 ? QFileInfo(paths.first()).fileName()
                                          : tr("объектов: %1").arg(paths.size());
  banner_->ask(tr("Удалить навсегда: %1? Это нельзя отменить.").arg(what), tr("Удалить"),
               [this, paths] { queue_->enqueue(OperationQueue::Kind::Delete, paths, QString()); });
}

// Drag and Drop: файлы брошены на панель, папку в ней или пункт сайдбара. Действие (Copy / Move / Link)
// выбрано модификаторами клавиатуры при сбросе. Работу выполняет очередь, поэтому GUI не блокируется.
void MainWindow::handleDrop(const QStringList &paths, const QString &destDir, int action) {
  const QString dest = QDir::cleanPath(destDir);
  QStringList ok;
  for (const QString &raw : paths) {
    const QString p = QDir::cleanPath(raw);
    const QFileInfo fi(p);
    if (fi.absolutePath() == dest) {
      continue; // уже лежит в этой папке
    }
    if (fi.isDir() && (dest == p || dest.startsWith(p + QLatin1Char('/')))) {
      continue; // папку нельзя копировать или переносить в саму себя
    }
    ok << p;
  }
  if (ok.isEmpty()) {
    banner_->showInfo(tr("Источник и цель совпадают: ничего не сделано"), 2500);
    return;
  }

  // Сброс на «Корзину»: настоящая корзина (с .trashinfo, можно восстановить), а не копирование в папку.
  const QString trash = QDir::homePath() + QStringLiteral("/.local/share/Trash/files");
  if (dest == QDir::cleanPath(trash)) {
    runInstant(tr("Перемещение в корзину…"), tr("В корзине: %1"),
               [ok] { return mango::fileops::moveToTrash(ok); });
    return;
  }

  OperationQueue::Kind kind = OperationQueue::Kind::Copy;
  switch (static_cast<Qt::DropAction>(action)) {
  case Qt::MoveAction: kind = OperationQueue::Kind::Move; break;
  case Qt::LinkAction: kind = OperationQueue::Kind::Symlink; break;
  default: break;
  }
  queue_->enqueue(kind, ok, dest);
}

// Быстрая операция в фоновом потоке (корзина). Один запуск за раз.
void MainWindow::runInstant(const QString &busyText, const QString &doneText,
                            std::function<mango::fileops::OpResult()> job) {
  if (opWatcher_.isRunning()) {
    banner_->showInfo(tr("Дождитесь окончания текущей операции"), 2500);
    return;
  }
  opDoneText_ = doneText;
  banner_->showBusy(busyText);
  opWatcher_.setFuture(QtConcurrent::run(std::move(job)));
}

// ---------- Сайдбар и диски ----------

void MainWindow::refreshDrives() {
  if (drivesWatcher_.isRunning()) {
    return;
  }
  drivesWatcher_.setFuture(QtConcurrent::run(listDrives));
}

void MainWindow::rebuildSidebar() {
  using mango::icons::Kind;
  sidebar_->clear();

  sidebar_->addSection(tr("Места"));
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
  place(QStandardPaths::MoviesLocation, tr("Video"), Kind::Videos); // Qt называет это «Movies»

  // Закладки пользователя; пропавшие папки не показываем, но и не удаляем из списка.
  QStringList shownBookmarks;
  for (const QString &b : std::as_const(bookmarks_)) {
    if (QFileInfo(b).isDir()) {
      shownBookmarks << b;
    }
  }
  if (!shownBookmarks.isEmpty()) {
    sidebar_->addSection(tr("Закладки"));
    for (const QString &b : std::as_const(shownBookmarks)) {
      const QString name = QFileInfo(b).fileName();
      sidebar_->addPlace(name.isEmpty() ? b : name, b, Kind::Folder);
    }
  }

  if (!drives_.isEmpty()) {
    sidebar_->addSection(tr("Диски"));
    for (const auto &d : drives_) {
      sidebar_->addPlace(d.first, d.second, Kind::Root);
    }
  }

  sidebar_->addSection(tr("Система"));
  sidebar_->addPlace(tr("Корень"), QStringLiteral("/"), Kind::Root);
  sidebar_->addPlace(QStringLiteral("etc"), QStringLiteral("/etc"), Kind::Config);
  const QString trash = QDir::homePath() + QStringLiteral("/.local/share/Trash/files");
  if (QFileInfo::exists(trash)) {
    sidebar_->addPlace(tr("Корзина"), trash, Kind::Trash);
  }
  if (active_ != nullptr) {
    sidebar_->setCurrentPath(active_->path());
  }
}

// Закладки из сайдбара как команды палитры; вызывается при каждой перестройке.
void MainWindow::registerBookmarks() {
  const QString prefix = QStringLiteral("bm.");
  palette_->clearCommands(prefix);
  for (int i = 0; i < sidebar_->count(); ++i) {
    const QString p = sidebar_->item(i)->data(Qt::UserRole).toString();
    if (p.isEmpty()) {
      continue; // заголовок секции
    }
    const QString id = prefix + p;
    const QString title = tr("Go to: ") + p;
    palette_->registerCommand({id, title, tr("bookmark"), [this, p] {
                                 active_->setPath(p);
                                 active_->focusView();
                               }});
  }
}

// ---------- Раскладка и панели ----------

// Чистая функция «ширина -> раскладка».
MainWindow::Layout MainWindow::layoutFor(int w, bool userPreview, bool userSidebar) {
  using namespace mango::theme::metrics;
  return {userPreview && w >= bpHidePreview, userSidebar, w < bpCollapseSidebar,
          w < bpCompactColumns};
}

void MainWindow::applyLayout() {
  const Layout l = layoutFor(width(), userPreview_, userSidebar_);
  const bool wasHidden = preview_->isHidden();
  preview_->setVisible(l.preview);
  if (l.preview && wasHidden) {
    preview_->showPath(active_->currentFile()); // догоняем выбор, сделанный при скрытой панели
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
  // Отложенно: к этому моменту раскладка уже применена и root_->width() актуальна.
  QTimer::singleShot(0, this, [this] { fitPreview(root_, preview_); });
}

void MainWindow::setActivePane(FileSystemPane *pane) {
  active_ = pane;
  updateActiveMarks();
  sidebar_->setCurrentPath(pane->path());
  statusBar()->showMessage(pane->summary());
}

// Рамка акцента — только у активной вкладки и только в dual-режиме.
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
    panes_->setSizes({1, 1}); // строго 50/50
    areaR_->current()->focusView();
  } else {
    setActivePane(areaL_->current());
    areaL_->current()->focusView();
  }
  updateActiveMarks();
}

void MainWindow::setupCommands() {
  // Подсказка в палитре = реальная привязка из конфига.
  auto reg = [this](const QString &id, const QString &title, const QString &hint, std::function<void()> fn) {
    palette_->registerCommand({id, title, hint, std::move(fn)});
  };
  reg(QStringLiteral("view.dual"), tr("Toggle dual pane"), keymap::hint(QStringLiteral("dual")),
      [this] { toggleDual(); });
  reg(QStringLiteral("view.grid"), tr("Toggle grid/list view"), {}, [this] {
    grid_ = !grid_;
    for (FileSystemPane *p : allPanes()) {
      p->setGridMode(grid_);
    }
  });
  reg(QStringLiteral("view.preview"), tr("Toggle preview"), {}, [this] {
    userPreview_ = !userPreview_;
    applyLayout();
  });
  reg(QStringLiteral("view.sidebar"), tr("Toggle sidebar"), keymap::hint(QStringLiteral("sidebar")), [this] {
    userSidebar_ = !userSidebar_;
    applyLayout();
  });
  // id не начинается с "theme.": такие команды пересоздаются при изменении списка тем.
  reg(QStringLiteral("view.nexttheme"), tr("Switch theme"), keymap::hint(QStringLiteral("toggleTheme")),
      [this] { cycleTheme(); });
  reg(QStringLiteral("nav.up"), tr("Go to parent directory"), keymap::hint(QStringLiteral("up")),
      [this] { active_->goUp(); });
  reg(QStringLiteral("nav.back"), tr("Back"), keymap::hint(QStringLiteral("back")), [this] { goBack(); });
  reg(QStringLiteral("nav.forward"), tr("Forward"), keymap::hint(QStringLiteral("forward")),
      [this] { goForward(); });
  reg(QStringLiteral("nav.bookmark"), tr("Toggle bookmark for this folder"),
      keymap::hint(QStringLiteral("bookmark")), [this] { toggleBookmark(); });
  reg(QStringLiteral("nav.filter"), tr("Filter files"), QStringLiteral("/"),
      [this] { active_->startFilter(); });

  reg(QStringLiteral("tab.new"), tr("New tab"), keymap::hint(QStringLiteral("newTab")), [this] { newTab(); });
  reg(QStringLiteral("tab.close"), tr("Close tab"), keymap::hint(QStringLiteral("closeTab")),
      [this] { closeTab(); });
  reg(QStringLiteral("tab.reopen"), tr("Reopen closed tab"), keymap::hint(QStringLiteral("reopenTab")),
      [this] { reopenTab(); });
  reg(QStringLiteral("tab.next"), tr("Next tab"), keymap::hint(QStringLiteral("nextTab")),
      [this] { cycleTab(1); });
  reg(QStringLiteral("tab.prev"), tr("Previous tab"), keymap::hint(QStringLiteral("prevTab")),
      [this] { cycleTab(-1); });

  reg(QStringLiteral("file.copy"), tr("Copy"), QStringLiteral("Ctrl+C"), [this] { copySelection(false); });
  reg(QStringLiteral("file.cut"), tr("Cut"), QStringLiteral("Ctrl+X"), [this] { copySelection(true); });
  reg(QStringLiteral("file.paste"), tr("Paste"), QStringLiteral("Ctrl+V"), [this] { pasteClipboard(); });
  reg(QStringLiteral("file.pastelink"), tr("Paste as symlinks"), {}, [this] { pasteAsSymlinks(); });
  reg(QStringLiteral("file.rename"), tr("Rename"), QStringLiteral("F2"), [this] { active_->renameCurrent(); });
  reg(QStringLiteral("file.newfolder"), tr("New folder"), QStringLiteral("Ctrl+Shift+N"),
      [this] { active_->newFolder(); });
  reg(QStringLiteral("file.trash"), tr("Move to trash"), QStringLiteral("Del"),
      [this] { deleteSelection(false); });
  reg(QStringLiteral("file.delete"), tr("Delete permanently"), QStringLiteral("Shift+Del"),
      [this] { deleteSelection(true); });
}