#include "FileSystemPane.hpp"
#include "BreadcrumbBar.hpp"
#include "Icons.hpp"
#include "Keymap.hpp"
#include "Theme.hpp"
#include <QAction>
#include <QClipboard>
#include <QContextMenuEvent>
#include <QCoreApplication>
#include <QDesktopServices>
#include <QDir>
#include <QDirIterator>
#include <QFileInfo>
#include <QFileSystemModel>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QItemSelectionModel>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QListView>
#include <QMenu>
#include <QMimeData>
#include <QPainter>
#include <QProcess>
#include <QStackedWidget>
#include <QStyle>
#include <QStyledItemDelegate>
#include <QTimer>
#include <QTreeView>
#include <QUrl>
#include <QVBoxLayout>
#include <QtConcurrent>
#include <atomic>
#include <functional>

namespace {
constexpr qint64 kSizeUnknown = -1;
constexpr qint64 kSizePending = -2;
constexpr qint64 kSizeCancelled = -3;

// Клавиша «как в латинской раскладке». Для кириллицы берём аппаратный код (xkb keycode),
// чтобы Ctrl+C/V/X/L и h/j/k/l работали на любой раскладке.
int latinKey(const QKeyEvent *ke) {
  const int k = ke->key();
  if (k >= Qt::Key_A && k <= Qt::Key_Z) {
    return k;
  }
  switch (ke->nativeScanCode()) {
  case 54: return Qt::Key_C;
  case 53: return Qt::Key_X;
  case 55: return Qt::Key_V;
  case 57: return Qt::Key_N;
  case 43: return Qt::Key_H;
  case 44: return Qt::Key_J;
  case 45: return Qt::Key_K;
  case 46: return Qt::Key_L;
  default: return k;
  }
}

// Рекурсивный размер каталога. Выполняется в пуле потоков.
// Симлинки не разворачиваются; псевдо-ФС пропускаются.
qint64 dirSize(const QString &path, const std::atomic<int> &gen, int myGen) {
  static const QStringList skip{QStringLiteral("/proc"), QStringLiteral("/sys"), QStringLiteral("/dev"),
                                QStringLiteral("/run")};
  for (const QString &s : skip) {
    const QString prefix = s + QLatin1Char('/');
    if (path == s || path.startsWith(prefix)) {
      return kSizeUnknown;
    }
  }
  qint64 total = 0;
  int n = 0;
  QDirIterator it(path, QDir::Files | QDir::Dirs | QDir::Hidden | QDir::NoDotAndDotDot | QDir::NoSymLinks,
                  QDirIterator::Subdirectories);
  while (it.hasNext()) {
    it.next();
    if ((++n & 255) == 0 && gen.load() != myGen) {
      return kSizeCancelled; // проверка отмены раз в 256 записей
    }
    const QFileInfo fi = it.fileInfo();
    if (!fi.isDir()) {
      total += fi.size();
    }
  }
  return total;
}

// Выполняется в пуле потоков. GUI не трогает.
GitInfo queryGit(const QString &dir) {
  GitInfo gi;
  auto run = [&](const QStringList &args, QByteArray &out) {
    QProcess p;
    p.setWorkingDirectory(dir);
    p.start(QStringLiteral("git"), args);
    if (!p.waitForFinished(5000) || p.exitCode() != 0) {
      return false;
    }
    out = p.readAllStandardOutput();
    return true;
  };
  QByteArray out;
  if (!run({QStringLiteral("rev-parse"), QStringLiteral("--show-toplevel")}, out)) {
    return gi;
  }
  gi.root = QString::fromUtf8(out).trimmed();
  if (run({QStringLiteral("rev-parse"), QStringLiteral("--abbrev-ref"), QStringLiteral("HEAD")}, out)) {
    gi.branch = QString::fromUtf8(out).trimmed();
  }
  if (!run({QStringLiteral("status"), QStringLiteral("--porcelain=v1"), QStringLiteral("-z"), QStringLiteral("-uall")},
           out)) {
    return gi;
  }
  // Запись: "XY path\0"
  for (const QByteArray &rec : out.split('\0')) {
    if (rec.size() < 4) {
      continue;
    }
    const char x = rec[0];
    const char y = rec[1];
    const QChar s = (x == '?')               ? QLatin1Char('?')
                    : (x == 'A' || y == 'A') ? QLatin1Char('+')
                    : (x == 'D' || y == 'D') ? QLatin1Char('D')
                                             : QLatin1Char('M');
    const QString abs = gi.root + QLatin1Char('/') + QString::fromUtf8(rec.mid(3));
    gi.status.insert(abs, s);
    // Помечаем родительские каталоги, чтобы видеть «грязные» папки.
    qsizetype i = abs.lastIndexOf(QLatin1Char('/'));
    while (i > gi.root.size()) {
      gi.status.insert(abs.left(i), QLatin1Char('M'));
      i = abs.lastIndexOf(QLatin1Char('/'), i - 1);
    }
  }
  return gi;
}

// Модель файлов с безопасным Drag and Drop. Стандартный QFileSystemModel при сбросе копирует и
// переносит файлы синхронно в GUI-потоке; здесь модель ничего не трогает, а только сообщает панели,
// что и куда сброшено. Саму работу делает очередь операций (прогресс, пауза, отмена).
class PaneModel : public QFileSystemModel {
public:
  using QFileSystemModel::QFileSystemModel;

  std::function<void(const QStringList &paths, const QString &dest, Qt::DropAction action)> onDrop;

  Qt::DropActions supportedDropActions() const override {
    return Qt::CopyAction | Qt::MoveAction | Qt::LinkAction;
  }
  Qt::DropActions supportedDragActions() const override {
    return Qt::CopyAction | Qt::MoveAction | Qt::LinkAction;
  }

  // Строка в режиме SelectRows состоит из нескольких колонок: принимаем сброс на папку в любой из них.
  Qt::ItemFlags flags(const QModelIndex &idx) const override {
    Qt::ItemFlags f = QFileSystemModel::flags(idx);
    if (idx.isValid() && idx.column() != 0 && isDir(idx)) {
      f |= Qt::ItemIsDropEnabled;
    }
    return f;
  }

  bool canDropMimeData(const QMimeData *d, Qt::DropAction, int, int, const QModelIndex &) const override {
    return d != nullptr && d->hasUrls();
  }

  bool dropMimeData(const QMimeData *d, Qt::DropAction action, int, int, const QModelIndex &parent) override {
    if (d == nullptr || !d->hasUrls() || !onDrop) {
      return false;
    }
    QString dest = parent.isValid() ? filePath(parent) : rootPath();
    if (!QFileInfo(dest).isDir()) {
      dest = QFileInfo(dest).absolutePath();
    }
    QStringList paths;
    for (const QUrl &u : d->urls()) {
      if (u.isLocalFile()) {
        paths << u.toLocalFile();
      }
    }
    if (paths.isEmpty()) {
      return false;
    }
    onDrop(paths, QDir::cleanPath(dest), action);
    return true; // событие принято; строки из модели при этом не удаляются (removeRows не реализован)
  }
};
} // namespace

// Делегат: иконка по типу + имя + git-метка справа; размеры в десятичных единицах.
class FileDelegate : public QStyledItemDelegate {
public:
  FileDelegate(const FileSystemPane *pane, QFileSystemModel *m)
      : QStyledItemDelegate(const_cast<FileSystemPane *>(pane)), pane_(pane), m_(m) {}

  QSize sizeHint(const QStyleOptionViewItem &o, const QModelIndex &) const override {
    return {o.rect.width(), mango::theme::metrics::rowHeight};
  }

  // Редактор переименования: выделяем имя без расширения (для файлов).
  void setEditorData(QWidget *ed, const QModelIndex &idx) const override {
    QStyledItemDelegate::setEditorData(ed, idx);
    if (auto *le = qobject_cast<QLineEdit *>(ed)) {
      const QString t = le->text();
      const int dot = t.lastIndexOf(QLatin1Char('.'));
      le->setSelection(0, (dot > 0 && !m_->isDir(idx)) ? dot : static_cast<int>(t.size()));
    }
  }

  // Редактор не закрывает иконку: сдвигаем вправо.
  void updateEditorGeometry(QWidget *ed, const QStyleOptionViewItem &o, const QModelIndex &) const override {
    ed->setGeometry(o.rect.adjusted(32, 1, -4, -1));
  }

  void paint(QPainter *p, const QStyleOptionViewItem &o, const QModelIndex &idx) const override {
    using namespace mango::theme;
    p->save();
    p->setRenderHint(QPainter::Antialiasing);
    const QRect r = o.rect.adjusted(2, 1, -2, -1);
    const bool sel = (o.state & QStyle::State_Selected) != 0;
    const bool hov = (o.state & QStyle::State_MouseOver) != 0;
    if (sel || hov) {
      p->setPen(Qt::NoPen);
      p->setBrush(elevated);
      p->drawRoundedRect(r, metrics::radiusSmall, metrics::radiusSmall);
    }
    if (sel && idx.column() == 0) {
      p->setBrush(accent);
      p->drawRoundedRect(QRect(r.left(), r.top() + 4, 2, r.height() - 8), 1, 1);
    }
    if (idx.column() == 0) {
      const bool isDir = m_->isDir(idx);
      const QChar g = pane_->git_.value(m_->filePath(idx));
      int right = r.right() - 6;
      if (!g.isNull()) {
        p->setPen(gitColor(g));
        const QString tag = QStringLiteral("[") + QString(g) + QStringLiteral("]");
        const int w = p->fontMetrics().horizontalAdvance(tag);
        p->drawText(QRect(right - w, r.top(), w, r.height()), Qt::AlignVCenter, tag);
        right -= w + 6;
      }
      const QRect icr(r.left() + 8, r.top() + (r.height() - 16) / 2, 16, 16);
      const QString name = idx.data().toString();
      const auto kind =
          isDir ? mango::icons::Kind::Folder : mango::icons::kindForSuffix(QFileInfo(name).suffix().toLower());
      mango::icons::paint(p, kind, icr);
      p->setPen(isDir ? accent : text);
      const QRect textRect(icr.right() + 8, r.top(), right - icr.right() - 8, r.height());
      p->drawText(textRect, Qt::AlignVCenter, p->fontMetrics().elidedText(name, Qt::ElideMiddle, textRect.width()));
    } else if (idx.column() == 1) {
      const QModelIndex nameIdx = idx.sibling(idx.row(), 0);
      QString sz;
      if (m_->isDir(nameIdx)) {
        const qint64 s = pane_->dirSizes_.value(m_->filePath(nameIdx), kSizePending);
        sz = s >= 0 ? mango::format::size(s) : (s == kSizePending ? QStringLiteral("…") : QStringLiteral("—"));
      } else {
        sz = mango::format::size(m_->size(nameIdx));
      }
      p->setPen(textDim);
      p->drawText(r.adjusted(4, 0, -8, 0), Qt::AlignVCenter | Qt::AlignRight, sz);
    } else {
      // Дата и время в фиксированном формате; колонка шире текста, чтобы не упираться в скроллбар.
      const QModelIndex nameIdx = idx.sibling(idx.row(), 0);
      p->setPen(textDim);
      p->drawText(r.adjusted(10, 0, -4, 0), Qt::AlignVCenter | Qt::AlignLeft,
                  m_->lastModified(nameIdx).toString(QStringLiteral("dd.MM.yyyy HH:mm")));
    }
    p->restore();
  }

private:
  const FileSystemPane *pane_;
  QFileSystemModel *m_;
};

FileSystemPane::FileSystemPane(QWidget *parent) : QFrame(parent) {
  setObjectName(QStringLiteral("Surface"));
  sizePool_.setMaxThreadCount(1);
  auto *paneModel = new PaneModel(this); // сканирует ФС в своём потоке + inotify
  model_ = paneModel;
  model_->setFilter(QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Hidden);
  model_->setNameFilterDisables(false);
  model_->setReadOnly(false); // нужно для переименования, mkdir и флагов Drag and Drop

  // Сброс файлов на панель: отсеиваем бессмысленное (уже лежит в этой папке, папка в саму себя)
  // и отдаём остальное окну, которое ставит задачу в очередь. Если делать нечего — молчим.
  paneModel->onDrop = [this](const QStringList &paths, const QString &dest, Qt::DropAction action) {
    QStringList ok;
    for (const QString &raw : paths) {
      const QString p = QDir::cleanPath(raw);
      const QFileInfo fi(p);
      if (fi.absolutePath() == dest) {
        continue;
      }
      if (fi.isDir() && (dest == p || dest.startsWith(p + QLatin1Char('/')))) {
        continue;
      }
      ok << p;
    }
    if (!ok.isEmpty()) {
      emit dropRequested(ok, dest, static_cast<int>(action));
    }
  };

  summaryTimer_ = new QTimer(this); // коалесцирует частые обновления статуса
  summaryTimer_->setSingleShot(true);
  summaryTimer_->setInterval(60);
  connect(summaryTimer_, &QTimer::timeout, this, &FileSystemPane::updateSummary);

  auto *delegate = new FileDelegate(this, model_);
  tree_ = new QTreeView;
  grid_ = new QListView;
  tree_->setModel(model_);
  grid_->setModel(model_);
  tree_->setItemDelegate(delegate);
  tree_->setRootIsDecorated(false);
  tree_->setUniformRowHeights(true);
  tree_->setItemsExpandable(false);
  tree_->setSortingEnabled(true);
  tree_->sortByColumn(0, Qt::AscendingOrder);
  tree_->setMouseTracking(true);
  tree_->setSelectionMode(QAbstractItemView::ExtendedSelection);
  tree_->setSelectionBehavior(QAbstractItemView::SelectRows);
  tree_->header()->setStretchLastSection(false);
  tree_->header()->setSectionResizeMode(0, QHeaderView::Stretch);
  tree_->header()->setSectionResizeMode(1, QHeaderView::Fixed); // Size
  tree_->header()->setSectionResizeMode(3, QHeaderView::Fixed); // Date Modified
  tree_->header()->resizeSection(1, 100);
  tree_->header()->resizeSection(3, 168);
  tree_->setColumnHidden(2, true);
  grid_->setViewMode(QListView::IconMode);
  grid_->setMovement(QListView::Static); // в режиме иконок по умолчанию они «ползают»; нужен именно Drag and Drop
  grid_->setResizeMode(QListView::Adjust);
  grid_->setGridSize({96, 84});
  grid_->setIconSize({40, 40});
  grid_->setWordWrap(true);
  grid_->setMouseTracking(true);
  grid_->setSelectionMode(QAbstractItemView::ExtendedSelection);

  const QList<QAbstractItemView *> views{tree_, grid_};
  for (QAbstractItemView *v : views) {
    v->setFrameShape(QFrame::NoFrame);
    // Иначе двойной клик и любая буква запускают редактирование (ломает открытие и vim-клавиши).
    // Переименование запускается только вручную: F2 -> renameCurrent().
    v->setEditTriggers(QAbstractItemView::NoEditTriggers);
    // Drag and Drop: тянуть файлы наружу и принимать их. По умолчанию копирование,
    // Shift = перенос, Ctrl+Shift = ссылка (это делает сам Qt по модификаторам).
    v->setDragDropMode(QAbstractItemView::DragDrop);
    v->setDefaultDropAction(Qt::CopyAction);
    v->setDropIndicatorShown(true);
    v->installEventFilter(this);
    v->viewport()->installEventFilter(this); // контекстное меню приходит в viewport
    connect(v, &QAbstractItemView::activated, this, &FileSystemPane::openIndex);
    connect(v->selectionModel(), &QItemSelectionModel::currentChanged, this, [this](const QModelIndex &c) {
      if (c.isValid()) {
        emit currentFileChanged(model_->filePath(c));
      }
    });
    connect(v->selectionModel(), &QItemSelectionModel::selectionChanged, this, [this] { summaryTimer_->start(); });
  }

  stack_ = new QStackedWidget;
  stack_->addWidget(tree_);
  stack_->addWidget(grid_);

  crumbs_ = new BreadcrumbBar;
  connect(crumbs_, &BreadcrumbBar::pathActivated, this, &FileSystemPane::setPath);
  connect(crumbs_, &BreadcrumbBar::editFinished, this, &FileSystemPane::focusView);
  branch_ = new QLabel;
  branch_->setStyleSheet(QStringLiteral("color:%1;").arg(mango::theme::accent.name()));
  filter_ = new QLineEdit;
  filter_->setPlaceholderText(tr("/ фильтр"));
  filter_->hide();
  filter_->installEventFilter(this);
  connect(filter_, &QLineEdit::textChanged, this, [this](const QString &t) {
    model_->setNameFilters(t.isEmpty() ? QStringList{} : QStringList{QStringLiteral("*") + t + QStringLiteral("*")});
  });

  auto *top = new QHBoxLayout;
  top->setContentsMargins(0, 0, 8, 0);
  top->addWidget(crumbs_, 1);
  top->addWidget(branch_);
  auto *l = new QVBoxLayout(this);
  l->setContentsMargins(4, 4, 4, 4);
  l->setSpacing(4);
  l->addLayout(top);
  l->addWidget(stack_, 1);
  l->addWidget(filter_);

  connect(&gitWatcher_, &QFutureWatcher<GitInfo>::finished, this, [this] {
    const GitInfo gi = gitWatcher_.result();
    git_ = gi.status;
    branch_->setText(gi.branch.isEmpty() ? QString() : QStringLiteral(" ") + gi.branch);
    view()->viewport()->update();
  });
  connect(model_, &QFileSystemModel::directoryLoaded, this, [this](const QString &d) {
    if (d == path_) {
      refreshGit();
      scanDirSizes();
      summaryTimer_->start();
      // Финальная попытка восстановить позицию: каталог загружен и отсортирован.
      QTimer::singleShot(0, this, [this] { tryRestore(true); });
    }
  });
  connect(model_, &QAbstractItemModel::rowsInserted, this, [this] { summaryTimer_->start(); });
  connect(model_, &QAbstractItemModel::rowsRemoved, this, [this] { summaryTimer_->start(); });
  setPath(QDir::homePath());
}

FileSystemPane::~FileSystemPane() {
  ++scanGen_;              // отменяем текущий подсчёт размеров
  sizePool_.waitForDone(); // поток не должен пережить панель
}

QAbstractItemView *FileSystemPane::view() const {
  return gridMode_ ? static_cast<QAbstractItemView *>(grid_) : static_cast<QAbstractItemView *>(tree_);
}

// Что выделить в newPath после перехода из oldPath.
// Если newPath — предок oldPath, это подкаталог, из которого мы вышли.
// Иначе — элемент, выбранный в newPath при прошлом посещении.
QString FileSystemPane::restoreTargetFor(const QString &newPath, const QString &oldPath) const {
  const QString base = newPath.endsWith(QLatin1Char('/')) ? newPath : newPath + QLatin1Char('/');
  if (oldPath.startsWith(base)) {
    const QString rel = oldPath.mid(base.size());
    const QString child = rel.section(QLatin1Char('/'), 0, 0);
    if (!child.isEmpty()) {
      return base + child;
    }
  }
  return lastChild_.value(newPath);
}

void FileSystemPane::setPath(const QString &dir) {
  if (!QFileInfo(dir).isDir()) {
    return;
  }
  const QString newPath = QDir::cleanPath(dir);
  const QString oldPath = path_;
  pendingSelect_.clear();
  if (!oldPath.isEmpty() && oldPath != newPath) {
    const QString cur = currentFile();
    if (!cur.isEmpty()) {
      lastChild_.insert(oldPath, cur); // запоминаем, где стояли, уходя из папки
    }
    pendingSelect_ = restoreTargetFor(newPath, oldPath);
  }
  ++scanGen_; // отмена подсчёта размеров для прежней папки
  path_ = newPath;
  filter_->clear();
  filter_->hide();
  const QModelIndex root = model_->setRootPath(path_);
  tree_->setRootIndex(root);
  grid_->setRootIndex(root);
  crumbs_->setPath(path_);
  git_.clear();
  refreshGit();
  summaryTimer_->start();
  emit pathChanged(path_);
  // Для уже загруженных каталогов directoryLoaded может не прийти: пробуем сразу.
  QTimer::singleShot(0, this, [this] { tryRestore(false); });
}

// Выделяет и центрирует pendingSelect_, когда элемент уже есть в модели.
// final=true — последняя попытка (после directoryLoaded): цель сбрасывается в любом случае.
void FileSystemPane::tryRestore(bool final) {
  if (pendingSelect_.isEmpty()) {
    return;
  }
  const QModelIndex root = view()->rootIndex();
  const QModelIndex idx = model_->index(pendingSelect_);
  const bool ok = idx.isValid() && idx.parent() == root && model_->rowCount(root) > 0;
  if (ok) {
    view()->setCurrentIndex(idx);
    view()->scrollTo(idx, QAbstractItemView::PositionAtCenter);
  }
  if (ok || final) {
    pendingSelect_.clear();
  }
}

void FileSystemPane::refreshGit() {
  if (gitWatcher_.isRunning()) {
    return; // коалесцируем: не копим задачи
  }
  gitWatcher_.setFuture(QtConcurrent::run(queryGit, path_));
}

// Фоновый подсчёт размеров папок текущего каталога (один поток, с отменой).
// Результаты кэшируются в dirSizes_; пока значения нет, делегат рисует «…».
void FileSystemPane::scanDirSizes() {
  const int gen = ++scanGen_;
  QStringList dirs;
  const QModelIndex root = view()->rootIndex();
  const int rows = model_->rowCount(root);
  for (int r = 0; r < rows; ++r) {
    const QModelIndex i = model_->index(r, 0, root);
    if (model_->isDir(i)) {
      dirs << model_->filePath(i);
    }
  }
  if (dirs.isEmpty()) {
    return;
  }
  // QThreadPool::start: результат не нужен, поэтому без QFuture (QtConcurrent::run помечен nodiscard).
  sizePool_.start([this, dirs, gen] {
    for (const QString &d : dirs) {
      if (scanGen_.load() != gen) {
        return;
      }
      const qint64 sz = dirSize(d, scanGen_, gen);
      if (sz == kSizeCancelled) {
        return;
      }
      QMetaObject::invokeMethod(
          this,
          [this, d, sz, gen] {
            if (scanGen_.load() == gen) {
              dirSizes_.insert(d, sz);
              view()->viewport()->update();
            }
          },
          Qt::QueuedConnection);
    }
  });
}

// Статусная строка: число элементов и суммарный размер выделенных файлов.
void FileSystemPane::updateSummary() {
  const int count = model_->rowCount(view()->rootIndex());
  int selected = 0;
  qint64 bytes = 0;
  const QModelIndexList sel = view()->selectionModel()->selectedIndexes();
  for (const QModelIndex &i : sel) {
    if (i.column() != 0) {
      continue;
    }
    ++selected;
    if (!model_->isDir(i)) {
      bytes += model_->size(i);
    }
  }
  summary_ = tr("Элементов: %1").arg(count);
  if (selected > 0) {
    summary_ += QStringLiteral(" · ") + tr("Выбрано: %1 (%2)").arg(selected).arg(mango::format::size(bytes));
  }
  emit summaryChanged(summary_);
}

void FileSystemPane::goUp() { setPath(QFileInfo(path_).dir().absolutePath()); }

QString FileSystemPane::currentFile() const {
  const auto i = view()->currentIndex();
  return i.isValid() ? model_->filePath(i) : QString();
}

QStringList FileSystemPane::selectedPaths() const {
  QStringList out;
  const QModelIndexList sel = view()->selectionModel()->selectedIndexes();
  for (const QModelIndex &i : sel) {
    if (i.column() == 0) {
      out << model_->filePath(i);
    }
  }
  if (out.isEmpty()) {
    const QString cur = currentFile();
    if (!cur.isEmpty()) {
      out << cur;
    }
  }
  return out;
}

void FileSystemPane::renameCurrent() {
  const QModelIndex i = view()->currentIndex();
  if (i.isValid()) {
    view()->edit(i.siblingAtColumn(0));
  }
}

void FileSystemPane::newFolder() {
  QString name = tr("Новая папка");
  const QDir d(path_);
  for (int n = 2; d.exists(name); ++n) {
    name = tr("Новая папка %1").arg(n);
  }
  const QModelIndex idx = model_->mkdir(view()->rootIndex(), name);
  if (!idx.isValid()) {
    return;
  }
  // Индекс появляется в представлении чуть позже: запускаем редактор отложенно.
  QTimer::singleShot(0, this, [this, pidx = QPersistentModelIndex(idx)] {
    if (pidx.isValid()) {
      const QModelIndex i = pidx;
      view()->setCurrentIndex(i);
      view()->scrollTo(i);
      view()->edit(i);
    }
  });
}

void FileSystemPane::openIndex(const QModelIndex &i) {
  const QString p = model_->filePath(i);
  if (model_->isDir(i)) {
    setPath(p);
  } else {
    QDesktopServices::openUrl(QUrl::fromLocalFile(p));
  }
}

void FileSystemPane::setCompact(bool on) {
  tree_->setColumnHidden(1, on);
  tree_->setColumnHidden(3, on);
}

void FileSystemPane::setGridMode(bool on) {
  gridMode_ = on;
  stack_->setCurrentIndex(on ? 1 : 0);
  summaryTimer_->start();
}

void FileSystemPane::setActive(bool on) {
  if (property("active").toBool() == on) {
    return;
  }
  setProperty("active", on);
  style()->unpolish(this); // перечитать QSS по динамическому свойству
  style()->polish(this);
  update();
}

void FileSystemPane::focusView() { view()->setFocus(); }

void FileSystemPane::startFilter() {
  filter_->show();
  filter_->setFocus();
}

void FileSystemPane::sendKey(int key) {
  QKeyEvent press(QEvent::KeyPress, key, Qt::NoModifier);
  QCoreApplication::sendEvent(view(), &press);
}

// Контекстное меню. Правый клик уже выделил элемент под курсором (это делает сам QAbstractItemView),
// поэтому действия работают с текущим выделением — так же, как горячие клавиши.
void FileSystemPane::showContextMenu(const QPoint &viewportPos, const QPoint &globalPos) {
  using namespace mango::theme;
  QAbstractItemView *v = view();
  const QModelIndex hit = v->indexAt(viewportPos);
  if (hit.isValid() && !v->selectionModel()->isSelected(hit)) {
    v->setCurrentIndex(hit);
  }

  QMenu menu(this);
  // Скруглённые углы: без системной рамки и с прозрачным фоном окна.
  menu.setWindowFlags(menu.windowFlags() | Qt::FramelessWindowHint | Qt::NoDropShadowWindowHint);
  menu.setAttribute(Qt::WA_TranslucentBackground);
  menu.setStyleSheet(QStringLiteral("QMenu{background:%1;border:1px solid %2;border-radius:10px;padding:5px;}"
                                    "QMenu::item{padding:6px 22px 6px 12px;border-radius:6px;color:%3;}"
                                    "QMenu::item:selected{background:%2;}"
                                    "QMenu::item:disabled{color:%4;}"
                                    "QMenu::separator{height:1px;background:%2;margin:5px 8px;}")
                         .arg(surface.name(), elevated.name(), text.name(), textDim.name()));

  const QMimeData *md = QGuiApplication::clipboard()->mimeData();
  const bool canPaste = md != nullptr && md->hasUrls();

  const auto add = [&](const QString &lbl, const QString &key, bool enabled, auto fn) {
    QString caption = lbl;
    if (!key.isEmpty()) {
      caption += QLatin1Char('\t'); // всё после табуляции Qt рисует как подсказку клавиш справа
      caption += key;
    }
    QAction *a = menu.addAction(caption);
    a->setEnabled(enabled);
    connect(a, &QAction::triggered, this, fn);
  };

  const auto copyPaths = [this](const QStringList &paths) {
    QGuiApplication::clipboard()->setText(paths.join(QLatin1Char('\n')));
    emit message(paths.size() == 1 ? tr("Путь скопирован") : tr("Пути скопированы: %1").arg(paths.size()));
  };

  if (hit.isValid()) {
    const QModelIndex nameIdx = hit.siblingAtColumn(0);
    const QString target = model_->filePath(nameIdx);
    const bool isDir = model_->isDir(nameIdx);
    const QStringList sel = selectedPaths();
    const bool multi = sel.size() > 1;

    add(tr("Открыть"), tr("Enter"), true, [this, target, isDir] {
      if (isDir) {
        setPath(target);
      } else {
        QDesktopServices::openUrl(QUrl::fromLocalFile(target));
      }
    });
    if (isDir && !multi) {
      add(tr("Открыть в новой вкладке"), QString(), true, [this, target] { emit openInNewTabRequested(target); });
      add(tr("Открыть в другой панели"), QString(), true, [this, target] { emit openInOtherPaneRequested(target); });
    }
    menu.addSeparator();
    add(tr("Вырезать"), QStringLiteral("Ctrl+X"), true, [this] { emit cutRequested(); });
    add(tr("Копировать"), QStringLiteral("Ctrl+C"), true, [this] { emit copyRequested(); });
    add(tr("Вставить"), QStringLiteral("Ctrl+V"), canPaste, [this] { emit pasteRequested(); });
    menu.addSeparator();
    add(tr("Переименовать"), QStringLiteral("F2"), !multi, [this] { renameCurrent(); });
    add(tr("Копировать путь"), QString(), true, [copyPaths, sel] { copyPaths(sel); });
    menu.addSeparator();
    add(tr("В корзину"), QStringLiteral("Del"), true, [this] { emit deleteRequested(false); });
    add(tr("Удалить навсегда"), QStringLiteral("Shift+Del"), true, [this] { emit deleteRequested(true); });
  } else {
    add(tr("Новая папка"), QStringLiteral("Ctrl+Shift+N"), true, [this] { newFolder(); });
    menu.addSeparator();
    add(tr("Вставить"), QStringLiteral("Ctrl+V"), canPaste, [this] { emit pasteRequested(); });
    add(tr("Вставить как ссылки"), QString(), canPaste, [this] { emit pasteLinksRequested(); });
    menu.addSeparator();
    add(tr("Закладка для этой папки"), keymap::hint(QStringLiteral("bookmark")), true,
        [this] { emit bookmarkRequested(); });
    add(tr("Открыть в новой вкладке"), keymap::hint(QStringLiteral("newTab")), true,
        [this] { emit openInNewTabRequested(path_); });
    add(tr("Копировать путь папки"), QString(), true, [copyPaths, p = path_] { copyPaths(QStringList{p}); });
  }
  menu.exec(globalPos);
}

bool FileSystemPane::eventFilter(QObject *o, QEvent *e) {
  if (e->type() == QEvent::FocusIn) {
    emit activated(this);
  }
  if (e->type() == QEvent::ContextMenu && (o == tree_->viewport() || o == grid_->viewport())) {
    auto *ce = static_cast<QContextMenuEvent *>(e);
    QPoint vp = ce->pos();
    QPoint global = ce->globalPos();
    if (ce->reason() == QContextMenuEvent::Keyboard) { // клавиша Menu: показываем у текущего элемента
      const QModelIndex c = view()->currentIndex();
      if (c.isValid()) {
        vp = view()->visualRect(c).center();
        global = view()->viewport()->mapToGlobal(vp);
      }
    }
    showContextMenu(vp, global);
    return true;
  }
  if (e->type() != QEvent::KeyPress) {
    return QFrame::eventFilter(o, e);
  }
  auto *ke = static_cast<QKeyEvent *>(e);
  if (o == filter_) {
    if (ke->key() == Qt::Key_Escape || ke->key() == Qt::Key_Return) {
      if (ke->key() == Qt::Key_Escape) {
        filter_->clear();
        filter_->hide();
      }
      focusView();
      return true;
    }
    return false;
  }
  // Сюда попадают только клавиши, нажатые при фокусе в списке; поле переименования
  // и фильтр получают события сами, поэтому Del/Ctrl+C в них работают как текст.
  const Qt::KeyboardModifiers mods = ke->modifiers();
  const int key = latinKey(ke);
  if (mods == Qt::ControlModifier) {
    switch (key) {
    case Qt::Key_C: emit copyRequested(); return true;
    case Qt::Key_X: emit cutRequested(); return true;
    case Qt::Key_V: emit pasteRequested(); return true;
    case Qt::Key_L: crumbs_->startEdit(); return true; // ввод пути вручную
    default: return false;
    }
  }
  if (mods == (Qt::ControlModifier | Qt::ShiftModifier) && key == Qt::Key_N) {
    newFolder();
    return true;
  }
  if (mods == Qt::ShiftModifier && key == Qt::Key_Delete) {
    emit deleteRequested(true);
    return true;
  }
  if (mods != Qt::NoModifier) {
    return false;
  }
  switch (key) {
  case Qt::Key_Delete: emit deleteRequested(false); return true;
  case Qt::Key_F2: renameCurrent(); return true;
  case Qt::Key_J: sendKey(Qt::Key_Down); return true; // Vim-навигация
  case Qt::Key_K: sendKey(Qt::Key_Up); return true;
  case Qt::Key_H:
  case Qt::Key_Backspace: goUp(); return true;
  case Qt::Key_L: {
    const auto i = view()->currentIndex();
    if (i.isValid()) {
      openIndex(i);
    }
    return true;
  }
  default: break;
  }
  return false;
}