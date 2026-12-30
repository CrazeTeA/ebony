#include <QElapsedTimer>
#include "TagPanel.hpp"
#include <algorithm>
#include "FileSystemPane.hpp"
#include "BreadcrumbBar.hpp"
#include "Icons.hpp"
#include "Keymap.hpp"
#include "SearchEngine.hpp"
#include "SearchResults.hpp"
#include "Theme.hpp"
#include "Tags.hpp"
#include <QAction>
#include <QCache>
#include <QClipboard>
#include <QImageReader>
#include <QPointer>
#include <QCollator>
#include <QContextMenuEvent>
#include <QCoreApplication>
#include <QCursor>
#include <QDesktopServices>
#include <QDir>
#include <QDirIterator>
#include <QFile>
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
#include <QLocale>
#include <QMenu>
#include <QMimeData>
#include <QMouseEvent>
#include <QPainter>
#include <QProcess>
#include <QScrollBar>
#include <QSignalBlocker>
#include <QSortFilterProxyModel>
#include <QStackedWidget>
#include <QStyle>
#include <QStyleHints>
#include <QStyledItemDelegate>
#include <QTimer>
#include <QTreeView>
#include <QUrl>
#include <QVBoxLayout>
#include <QtConcurrent>
#include <algorithm>
#include <atomic>
#include <functional>
#include "FsUtil.hpp"
#include "InfoPanel.hpp"
#include "OpenWith.hpp"
#include <QFileDialog>
#include "PickerDialog.hpp"
#include <QIcon>
#include <QMimeDatabase>
#include <QSettings>
#include <QShowEvent>
#include "Archive.hpp"
#include "CompressPanel.hpp"
#include "ImageConvert.hpp"
#include "ArchiveView.hpp"
#include "FileOps.hpp"
#include <QPushButton>
#include <QAbstractFileIconProvider>
#include <QDebug>
#include <QElapsedTimer>
#include <sys/resource.h>
#include <sys/syscall.h>
#include <unistd.h>
#include <QMessageBox>
#include <algorithm>
#include "Settings.hpp"

namespace {
constexpr qint64 kSizeUnknown = -1;

// The vim cursor is drawn like a hovered row (no accent bar); the views carry the state as properties.
void applyVimLook(QAbstractItemView *a, QAbstractItemView *b, bool vim, bool plain) {
  for (QAbstractItemView *v : {a, b}) {
    v->setProperty("vimCursor", vim);
    v->setProperty("vimPlain", plain);
    v->viewport()->update();
  }
}
constexpr qint64 kSizePending = -2;
constexpr qint64 kSizeCancelled = -3;

// The size of the icons of the list (Settings: view/iconSize, shared with the icon view) and the row height it needs.
int listIconSide() {
  const QString size = Settings::instance().text(QStringLiteral("view/iconSize"));
  if (size == QLatin1String("small")) {
    return 16;
  }
  if (size == QLatin1String("large")) {
    return 28;
  }
  return 20;
}

int listRowHeight() {
  return std::max(static_cast<int>(mango::theme::metrics::rowHeight), listIconSide() + 8);
}

// The text grows with the icons (Settings: view/iconSize): small = as it was, medium and large are bigger.
double fontScale() {
  const QString size = Settings::instance().text(QStringLiteral("view/iconSize"));
  if (size == QLatin1String("small")) {
    return 1.0;
  }
  if (size == QLatin1String("large")) {
    return 1.45;
  }
  return 1.15;
}

QFont scaledFont(const QFont &base) {
  QFont f = base;
  if (f.pointSizeF() > 0) {
    f.setPointSizeF(f.pointSizeF() * fontScale());
  } else if (f.pixelSize() > 0) {
    f.setPixelSize(qRound(f.pixelSize() * fontScale()));
  }
  return f;
}
const QString kGnomeCopied = QStringLiteral("x-special/gnome-copied-files");
  QString dateText(const QDateTime &t) {
    const QString f = Settings::instance().text(QStringLiteral("files/dateFormat"));
    if (f == QLatin1String("system")) {
      return QLocale::system().toString(t, QLocale::ShortFormat);
    }
    return t.toString(f);
  }


  // EBONY_TRACE_NAV=1 prints how long opening a folder takes and when the window stops responding.
  bool traceNav() {
    static const bool on = qEnvironmentVariableIntValue("EBONY_TRACE_NAV") > 0;
    return on;
  }
  QElapsedTimer g_navClock;
  QString g_navPath;
  bool g_navRows = false;
  void navLog(const QString &what) {
    qInfo().noquote() << QStringLiteral("[nav] %1 ms  %2  %3").arg(g_navClock.elapsed(), 5).arg(what, g_navPath);
  }

  // Ebony draws the icons of the list itself, so the model only needs a cheap generic icon (grid view):
  // no MIME lookups and no .directory files for every entry.
  class LightIcons : public QAbstractFileIconProvider {
  public:
    QIcon icon(IconType type) const override { return type == Folder ? folder() : file(); }
    QIcon icon(const QFileInfo &info) const override { return info.isDir() ? folder() : file(); }

  private:
    static QIcon folder() {
      static const QIcon i = QIcon::fromTheme(QStringLiteral("folder"));
      return i;
    }
    static QIcon file() {
      static const QIcon i = QIcon::fromTheme(QStringLiteral("text-x-generic"));
      return i;
    }
  };

// The key "as on a Latin layout". The hardware code (xkb keycode) is used so that
// Ctrl+A/C/F/V/X/N/L, h/j/k/l and "/" work on any keyboard layout.
  int latinKey(const QKeyEvent *ke) {
    const int k = ke->key();
    if (k >= Qt::Key_A && k <= Qt::Key_Z) {
      return k;
    }
    // xkb codes (evdev + 8) of the letter rows: the same physical key on any layout
    const quint32 sc = ke->nativeScanCode();
    const auto row = [sc](quint32 first, std::string_view letters) -> int {
      return sc >= first && sc < first + letters.size() ? static_cast<int>(letters[sc - first]) : 0;
    };
    if (const int r = row(24, "QWERTYUIOP")) {
      return r;
    }
    if (const int r = row(38, "ASDFGHJKL")) {
      return r;
    }
    if (const int r = row(52, "ZXCVBNM")) {
      return r;
    }
    return sc == 61 ? static_cast<int>(Qt::Key_Slash) : k;
  }

// Recursive size of a directory. Runs in a thread pool.
// Symlinks are not followed; pseudo file systems are skipped.
  // Recursive size of a directory. Runs in a thread pool; remote mounts and pseudo file systems are skipped.
  qint64 dirSize(const QString &path, const QSet<QString> &mounts, const std::atomic<int> &gen, int myGen) {
  static const QStringList skip{QStringLiteral("/proc"), QStringLiteral("/sys"), QStringLiteral("/dev"),
                                QStringLiteral("/run")};
  for (const QString &s : skip) {
    if (path == s || path.startsWith(s + QLatin1Char('/'))) {
      return kSizeUnknown;
    }
  }
  if (mounts.contains(path)) {
    return kSizeUnknown;
  }
  const mango::fsutil::Totals t =
      mango::fsutil::folderTotals(path, [&gen, myGen] { return gen.load() != myGen; }, &mounts);
  return t.cancelled ? kSizeCancelled : t.bytes;
}

// "drwxr-xr-x" like ls -l, and the octal form "755".
QString permText(const QFileInfo &fi) {
  struct Bit {
    QFileDevice::Permission perm;
    char c;
  };
  static const Bit bits[] = {{QFileDevice::ReadOwner, 'r'},  {QFileDevice::WriteOwner, 'w'},
                             {QFileDevice::ExeOwner, 'x'},   {QFileDevice::ReadGroup, 'r'},
                             {QFileDevice::WriteGroup, 'w'}, {QFileDevice::ExeGroup, 'x'},
                             {QFileDevice::ReadOther, 'r'},  {QFileDevice::WriteOther, 'w'},
                             {QFileDevice::ExeOther, 'x'}};
  const QFileDevice::Permissions p = fi.permissions();
  QString s(1, fi.isSymLink() ? QLatin1Char('l') : fi.isDir() ? QLatin1Char('d') : QLatin1Char('-'));
  for (const Bit &b : bits) {
    s += p.testFlag(b.perm) ? QLatin1Char(b.c) : QLatin1Char('-');
  }
  return s;
}

QString permOctal(const QFileInfo &fi) {
  const QFileDevice::Permissions p = fi.permissions();
  const auto digit = [&](QFileDevice::Permission r, QFileDevice::Permission w, QFileDevice::Permission x) {
    return (p.testFlag(r) ? 4 : 0) + (p.testFlag(w) ? 2 : 0) + (p.testFlag(x) ? 1 : 0);
  };
  return QString::number(digit(QFileDevice::ReadOwner, QFileDevice::WriteOwner, QFileDevice::ExeOwner)) +
         QString::number(digit(QFileDevice::ReadGroup, QFileDevice::WriteGroup, QFileDevice::ExeGroup)) +
         QString::number(digit(QFileDevice::ReadOther, QFileDevice::WriteOther, QFileDevice::ExeOther));
}

// While a context menu is open (vim: the c key), h j k l move in it like the arrow keys.
class VimMenuKeys : public QObject {
public:
  bool eventFilter(QObject *o, QEvent *e) override {
    if (e->type() != QEvent::KeyPress || qobject_cast<QMenu *>(o) == nullptr) {
      return false;
    }
    const auto *ke = static_cast<QKeyEvent *>(e);
    if (ke->modifiers() != Qt::NoModifier) {
      return false;
    }
    int to = 0;
    switch (latinKey(ke)) {
    case Qt::Key_J: to = Qt::Key_Down; break;
    case Qt::Key_K: to = Qt::Key_Up; break;
    case Qt::Key_L: to = Qt::Key_Right; break;
    case Qt::Key_H: to = Qt::Key_Left; break;
    default: return false;
    }
    QKeyEvent arrow(QEvent::KeyPress, to, Qt::NoModifier);
    QCoreApplication::sendEvent(o, &arrow);
    return true;
  }
};

// Runs in a thread pool. Never touches the GUI.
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
  // Record: "XY path\0"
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
    // Mark the parent directories too, so that "dirty" folders are visible.
    qsizetype i = abs.lastIndexOf(QLatin1Char('/'));
    while (i > gi.root.size()) {
      gi.status.insert(abs.left(i), QLatin1Char('M'));
      i = abs.lastIndexOf(QLatin1Char('/'), i - 1);
    }
  }
  return gi;
}

// File model with safe Drag and Drop. The stock QFileSystemModel copies and moves files synchronously
// on the GUI thread when something is dropped; here the model touches nothing and only reports to the pane
// what was dropped and where. The work itself is done by the operation queue (progress, pause, cancel).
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

  // A row in SelectRows mode consists of several columns: accept a drop on a folder in any of them.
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
    return true; // the event is accepted; rows are not removed from the model (removeRows is not implemented)
  }
};

// Sorting: folders always come first, whatever the column and the order; names are compared naturally
// ("file2" before "file10"). QFileSystemModel itself does this only for the Name column.
class PaneProxy : public QSortFilterProxyModel {
public:
  explicit PaneProxy(QObject *parent) : QSortFilterProxyModel(parent) {
    collator_.setNumericMode(true);
    collator_.setCaseSensitivity(Qt::CaseInsensitive);
  }

  // The hidden "Type" column of the file model shows the access rights.
  QVariant headerData(int section, Qt::Orientation o, int role) const override {
    if (o == Qt::Horizontal && section == 2 && role == Qt::DisplayRole) {
      return QCoreApplication::translate("FileSystemPane", "Permissions");
    }
    return QSortFilterProxyModel::headerData(section, o, role);
  }

protected:
  bool lessThan(const QModelIndex &l, const QModelIndex &r) const override {
    const auto *fs = qobject_cast<const QFileSystemModel *>(sourceModel());
    if (fs == nullptr) {
      return QSortFilterProxyModel::lessThan(l, r);
    }
    const bool ld = fs->isDir(l);
    const bool rd = fs->isDir(r);
    if (ld != rd) {
      // The comparison is inverted for the descending order, so folders stay on top in both orders.
      return ld == (sortOrder() == Qt::AscendingOrder);
    }
    switch (l.column()) {
    case 1:
      if (!ld) {
        const qint64 a = fs->size(l);
        const qint64 b = fs->size(r);
        if (a != b) {
          return a < b;
        }
      }
      break;
    case 3: {
      const QDateTime a = fs->lastModified(l);
      const QDateTime b = fs->lastModified(r);
      if (a != b) {
        return a < b;
      }
      break;
    }
    default: break;
    }
    return keyOf(fs->fileName(l)).compare(keyOf(fs->fileName(r))) < 0;
  }

private:
  // A sort key is slow to make and fast to compare: one key per name instead of a collation on every comparison.
  QCollatorSortKey keyOf(const QString &name) const {
    const auto it = keys_.constFind(name);
    if (it != keys_.constEnd()) {
      return it.value();
    }
    if (keys_.size() > 100000) {
      keys_.clear();
    }
    return keys_.insert(name, collator_.sortKey(name)).value();
  }
  QCollator collator_;
  mutable QHash<QString, QCollatorSortKey> keys_;
};

// Thumbnails of pictures for the icon view. A thumbnail is decoded in a thread pool (never on the GUI thread) and
// kept in a memory cache; the view is repainted when it is ready, until then the usual icon is drawn.
namespace thumbs {
constexpr qint64 kMaxFile = 64LL * 1024 * 1024; // bigger files are not decoded for a preview
constexpr int kMaxCached = 1500;

struct State {
  QCache<QString, QPixmap> pixmaps;
  QSet<QString> pending; // being decoded now
  QSet<QString> failed;  // not a picture after all: not tried again
  QThreadPool pool;
  State() : pixmaps(kMaxCached) { pool.setMaxThreadCount(2); }
};

State &state() {
  static State *s = new State; // never freed: pixmaps must not be destroyed after the application is gone
  return *s;
}

bool isImageName(const QString &name) {
  static const QSet<QString> formats = [] {
    QSet<QString> out;
    for (const QByteArray &f : QImageReader::supportedImageFormats()) {
      out.insert(QString::fromLatin1(f).toLower());
    }
    return out;
  }();
  const QString suffix = QFileInfo(name).suffix().toLower();
  return !suffix.isEmpty() && formats.contains(suffix);
}

// The thumbnail if it is ready; otherwise it is requested and a null pixmap is returned.
QPixmap get(const QString &path, qint64 mtime, qint64 fileSize, int side, QWidget *viewport) {
  State &st = state();
  const qreal dpr = viewport->devicePixelRatioF();
  const int px = qRound(side * dpr);
  const QString key = path + QLatin1Char('|') + QString::number(mtime) + QLatin1Char('|') + QString::number(px);
  if (const QPixmap *hit = st.pixmaps.object(key)) {
    return *hit;
  }
  if (fileSize > kMaxFile || st.failed.contains(key) || st.pending.contains(key)) {
    return QPixmap();
  }
  st.pending.insert(key);
  const QPointer<QWidget> guard(viewport);
  st.pool.start([key, path, px, dpr, guard] {
    QImageReader reader(path);
    // A picture turned by EXIF is scaled after reading: scaling before the turn would squash it.
    const bool plain = reader.transformation() == QImageIOHandler::TransformationNone;
    reader.setAutoTransform(true);
    QSize sz = reader.size();
    if (plain && sz.isValid() && (sz.width() > px || sz.height() > px)) {
      sz.scale(px, px, Qt::KeepAspectRatio);
      reader.setScaledSize(sz);
    }
    QImage img = reader.read();
    if (!img.isNull() && (img.width() > px || img.height() > px)) {
      img = img.scaled(px, px, Qt::KeepAspectRatio, Qt::SmoothTransformation);
    }
    QMetaObject::invokeMethod(
        QCoreApplication::instance(),
        [key, img, dpr, guard] {
          State &s = state();
          s.pending.remove(key);
          if (img.isNull()) {
            s.failed.insert(key);
            return;
          }
          QPixmap pm = QPixmap::fromImage(img);
          pm.setDevicePixelRatio(dpr);
          s.pixmaps.insert(key, new QPixmap(pm));
          if (!guard.isNull()) {
            guard->update();
          }
        },
        Qt::QueuedConnection);
  });
  return QPixmap();
}
} // namespace thumbs

// Icon grid: the same look as the default one, but items cut to the clipboard are drawn dimmed.
class DimDelegate : public QStyledItemDelegate {
public:
  DimDelegate(const QSet<QString> &cut, const QSet<QString> &copied, QObject *parent)
      : QStyledItemDelegate(parent), cut_(cut), copied_(copied) {}

  // The icons are drawn by Ebony itself (the same ones as in the list), so they are there even without an icon
  // theme. The name goes under the icon; items cut to the clipboard are drawn dimmed.
  void paint(QPainter *p, const QStyleOptionViewItem &o, const QModelIndex &idx) const override {
    using namespace mango::theme;
    const auto *proxy = qobject_cast<const QSortFilterProxyModel *>(idx.model());
    const auto *fs = proxy != nullptr ? qobject_cast<const QFileSystemModel *>(proxy->sourceModel()) : nullptr;
    const bool isDir = fs != nullptr && fs->isDir(proxy->mapToSource(idx));
    const QString name = idx.data().toString();
    p->save();
    p->setRenderHint(QPainter::Antialiasing);
    p->setFont(scaledFont(o.font));
    if (cut_.contains(idx.data(QFileSystemModel::FilePathRole).toString())) {
      p->setOpacity(0.4);
    }
    const QRect cell = o.rect.adjusted(2, 2, -2, -2);
    const bool sel = (o.state & QStyle::State_Selected) != 0;
    const bool hov = (o.state & QStyle::State_MouseOver) != 0;
    const auto *iv = qobject_cast<const QAbstractItemView *>(o.widget);
    const bool vimCur = iv != nullptr && iv->property("vimCursor").toBool() && iv->currentIndex().isValid() &&
                        iv->currentIndex().row() == idx.row() && iv->currentIndex().parent() == idx.parent();
    const bool vimPlain = iv != nullptr && iv->property("vimPlain").toBool();
    const bool outline = sel && !(vimPlain && vimCur); // the vim cursor alone looks like a hover
    if (sel || hov || vimCur) {
      p->setPen(Qt::NoPen);
      p->setBrush(elevated);
      p->drawRoundedRect(cell, metrics::radiusSmall, metrics::radiusSmall);
    }
    if (copied_.contains(idx.data(QFileSystemModel::FilePathRole).toString())) {
      QColor tint = accent;
      tint.setAlpha(34);
      p->setPen(Qt::NoPen);
      p->setBrush(tint);
      p->drawRoundedRect(cell, metrics::radiusSmall, metrics::radiusSmall);
      p->setBrush(accent);
      p->drawRoundedRect(QRect(cell.right() - 2, cell.top() + 6, 3, cell.height() - 12), 1, 1);
    }
    if (vimCur && outline) {
      QColor over = accent;
      over.setAlpha(44);
      p->setPen(Qt::NoPen);
      p->setBrush(over);
      p->drawRoundedRect(cell, metrics::radiusSmall, metrics::radiusSmall);
    }
    if (outline) {
      p->setPen(QPen(accent, 1));
      p->setBrush(Qt::NoBrush);
      p->drawRoundedRect(cell.adjusted(0, 0, -1, -1), metrics::radiusSmall, metrics::radiusSmall);
    }
    const int side = std::max(16, o.decorationSize.width());
    const QRect icon(cell.center().x() - side / 2, cell.top() + 4, side, side);
    const auto kind =
        isDir ? mango::icons::Kind::Folder
              : mango::icons::kindForFile(QFileInfo(idx.data(QFileSystemModel::FilePathRole).toString()));
    bool thumb = false;
    const auto *view = qobject_cast<const QAbstractItemView *>(o.widget);
    if (!isDir && fs != nullptr && view != nullptr && Settings::instance().flag(QStringLiteral("view/thumbnails")) &&
        thumbs::isImageName(name)) {
      const QModelIndex src = proxy->mapToSource(idx);
      const QPixmap pm = thumbs::get(fs->filePath(src), fs->lastModified(src).toMSecsSinceEpoch(), fs->size(src), side,
                                     view->viewport());
      if (!pm.isNull()) {
        const QSizeF sz = pm.deviceIndependentSize();
        const QRectF target(icon.center().x() - sz.width() / 2.0, icon.center().y() - sz.height() / 2.0, sz.width(),
                            sz.height());
        p->drawPixmap(target, pm, QRectF(QPointF(0, 0), QSizeF(pm.size())));
        p->setPen(QPen(border, 1));
        p->setBrush(Qt::NoBrush);
        p->drawRoundedRect(target.adjusted(0.5, 0.5, -0.5, -0.5), 2, 2);
        thumb = true;
      }
    }
    if (!thumb) {
      mango::icons::paint(p, kind, icon);
    }
    const QStringList tagNames = mango::tags::read(idx.data(QFileSystemModel::FilePathRole).toString());
    if (!tagNames.isEmpty()) {
      const int d = 9;
      const int shown = static_cast<int>(std::min<qsizetype>(tagNames.size(), 4));
      int x = cell.right() - 6 - d;
      p->setPen(QPen(surface, 1)); // a ring: the dot is seen on any icon
      for (int i = 0; i < shown; ++i) {
        p->setBrush(mango::tags::color(tagNames[i]));
        p->drawEllipse(QRect(x, cell.top() + 6, d, d));
        x -= d - 2;
      }
    }
    const QRect textRect(cell.left() + 3, icon.bottom() + 5, cell.width() - 6, cell.bottom() - icon.bottom() - 5);
    const QFontMetrics fm = p->fontMetrics();
    const int lines = std::max(1, textRect.height() / fm.lineSpacing());
    p->setPen(isDir ? accent : text);
    p->setClipRect(textRect);
    p->drawText(textRect, Qt::AlignHCenter | Qt::AlignTop | Qt::TextWrapAnywhere,
                fm.elidedText(name, Qt::ElideMiddle, (textRect.width() - 2) * lines));
    p->restore();
  }

  // Without this the size comes from the text only and the item is a thin strip inside its cell.
  QSize sizeHint(const QStyleOptionViewItem &o, const QModelIndex &idx) const override {
    if (const auto *lv = qobject_cast<const QListView *>(o.widget)) {
      return lv->gridSize();
    }
    return QStyledItemDelegate::sizeHint(o, idx);
  }

private:
  const QSet<QString> &cut_;
  const QSet<QString> &copied_;
};
} // namespace

// The rubber band: a rectangle in the accent color of the theme, drawn over the list.
class BandWidget : public QWidget {
public:
  explicit BandWidget(QWidget *parent) : QWidget(parent) {
    setAttribute(Qt::WA_TransparentForMouseEvents);
    setStyleSheet(QStringLiteral("background:transparent;")); // the global QSS would paint a solid background
    hide();
  }

protected:
  void paintEvent(QPaintEvent *) override {
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    QColor fill = mango::theme::accent;
    fill.setAlpha(46);
    QColor line = mango::theme::accent;
    line.setAlpha(210);
    p.setPen(QPen(line, 1));
    p.setBrush(fill);
    p.drawRoundedRect(QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5), 3, 3);
  }
};

// Delegate: icon by type + name + git tag on the right; sizes in decimal units.
// Items cut to the clipboard are drawn dimmed.
class FileDelegate : public QStyledItemDelegate {
public:
  FileDelegate(const FileSystemPane *pane, const QSortFilterProxyModel *proxy, const QFileSystemModel *fs)
      : QStyledItemDelegate(const_cast<FileSystemPane *>(pane)), pane_(pane), proxy_(proxy), fs_(fs) {}

  void setModel(const QFileSystemModel *fs) { fs_ = fs; } // the pane replaces its model on refresh

  QSize sizeHint(const QStyleOptionViewItem &o, const QModelIndex &) const override {
    return QSize(o.rect.width(), listRowHeight());
  }

  // Rename editor: select the name without the extension (for files).
  void setEditorData(QWidget *ed, const QModelIndex &idx) const override {
    QStyledItemDelegate::setEditorData(ed, idx);
    if (auto *le = qobject_cast<QLineEdit *>(ed)) {
      const QString t = le->text();
      const int dot = t.lastIndexOf(QLatin1Char('.'));
      le->setSelection(0, (dot > 0 && !fs_->isDir(proxy_->mapToSource(idx))) ? dot : static_cast<int>(t.size()));
    }
  }

  // The editor must not cover the icon: shift it to the right.
  void updateEditorGeometry(QWidget *ed, const QStyleOptionViewItem &o, const QModelIndex &) const override {
    ed->setGeometry(o.rect.adjusted(16 + listIconSide(), 1, -4, -1));
    ed->setFont(scaledFont(o.font));
  }

  void paint(QPainter *p, const QStyleOptionViewItem &o, const QModelIndex &idx) const override {
    using namespace mango::theme;
    const QModelIndex nameIdx = idx.sibling(idx.row(), 0);
    const QModelIndex srcName = proxy_->mapToSource(nameIdx);
    const QString path = fs_->filePath(srcName);
    p->save();
    p->setRenderHint(QPainter::Antialiasing);
    p->setFont(scaledFont(o.font));
    if (pane_->cutPaths_.contains(path)) {
      p->setOpacity(0.42); // cut: the item is still there, but visibly "on its way"
    }
    const QRect r = o.rect.adjusted(2, 1, -2, -1);
    const bool sel = (o.state & QStyle::State_Selected) != 0;
    const bool hov = (o.state & QStyle::State_MouseOver) != 0;
    const auto *iv = qobject_cast<const QAbstractItemView *>(o.widget);
    const bool vimCur = iv != nullptr && iv->property("vimCursor").toBool() && iv->currentIndex().isValid() &&
                        iv->currentIndex().row() == idx.row() && iv->currentIndex().parent() == idx.parent();
    const bool vimPlain = iv != nullptr && iv->property("vimPlain").toBool();
    const bool bar = sel && !(vimPlain && vimCur); // the vim cursor alone looks like a hover, without the bar
    if (sel || hov || vimCur) {
      p->setPen(Qt::NoPen);
      p->setBrush(elevated);
      p->drawRoundedRect(r, metrics::radiusSmall, metrics::radiusSmall);
    }
    if (pane_->copiedPaths_.contains(path)) { // copied: a tint over the row and a stripe at its right end
      QColor tint = accent;
      tint.setAlpha(34);
      p->setPen(Qt::NoPen);
      p->setBrush(tint);
      p->drawRoundedRect(r, metrics::radiusSmall, metrics::radiusSmall);
      int last = idx.column();
      if (const auto *tv = qobject_cast<const QTreeView *>(o.widget)) {
        last = tv->header()->count() - 1;
        while (last > 0 && tv->isColumnHidden(last)) {
          --last;
        }
      }
      if (idx.column() == last) {
        p->setBrush(accent);
        p->drawRoundedRect(QRect(r.right() - 2, r.top() + 4, 3, r.height() - 8), 1, 1);
      }
    }
    if (vimCur && bar) { // the cursor on a marked row: a little stronger than the other marks
      QColor over = accent;
      over.setAlpha(44);
      p->setPen(Qt::NoPen);
      p->setBrush(over);
      p->drawRoundedRect(r, metrics::radiusSmall, metrics::radiusSmall);
    }
    if (bar && idx.column() == 0) {
      p->setPen(Qt::NoPen);
      p->setBrush(accent);
      p->drawRoundedRect(QRect(r.left(), r.top() + 4, 2, r.height() - 8), 1, 1);
    }
    if (idx.column() == 0) {
      const bool isDir = fs_->isDir(srcName);
      const QChar g = pane_->git_.value(path);
      int right = r.right() - 6;
      if (!g.isNull()) {
        p->setPen(gitColor(g));
        const QString tag = QStringLiteral("[") + QString(g) + QStringLiteral("]");
        const int w = p->fontMetrics().horizontalAdvance(tag);
        p->drawText(QRect(right - w, r.top(), w, r.height()), Qt::AlignVCenter, tag);
        right -= w + 6;
      }
      const QStringList tagNames = mango::tags::read(path);
      if (!tagNames.isEmpty()) {
        const int d = std::max(8, listIconSide() / 2);
        const int shown = static_cast<int>(std::min<qsizetype>(tagNames.size(), 4));
        p->setPen(Qt::NoPen);
        for (int i = 0; i < shown; ++i) {
          p->setBrush(mango::tags::color(tagNames[i]));
          p->drawEllipse(QRect(right - d, r.top() + (r.height() - d) / 2, d, d));
          right -= d + 4;
        }
        right -= 2;
      }
      const int iconSide = listIconSide();
      const QRect icr(r.left() + 8, r.top() + (r.height() - iconSide) / 2, iconSide, iconSide);
      const QString name = idx.data().toString();
      const auto kind = isDir ? mango::icons::Kind::Folder : mango::icons::kindForFile(fs_->fileInfo(srcName));
      mango::icons::paint(p, kind, icr);
      p->setPen(isDir ? accent : text);
      const QRect textRect(icr.right() + 8, r.top(), right - icr.right() - 8, r.height());
      p->drawText(textRect, Qt::AlignVCenter, p->fontMetrics().elidedText(name, Qt::ElideMiddle, textRect.width()));
    } else if (idx.column() == 1) {
      QString sz;
      if (fs_->isDir(srcName)) {
        const qint64 s = pane_->dirSizes_.value(path, kSizePending);
        sz = s >= 0 ? mango::format::size(s) : (s == kSizePending ? QStringLiteral("…") : QStringLiteral("—"));
      } else {
        sz = mango::format::size(fs_->size(srcName));
      }
      p->setPen(textDim);
      p->drawText(r.adjusted(4, 0, -8, 0), Qt::AlignVCenter | Qt::AlignRight, sz);
    } else if (idx.column() == 2) {
      p->setPen(textDim);
      p->drawText(r.adjusted(10, 0, -4, 0), Qt::AlignVCenter | Qt::AlignLeft, permText(fs_->fileInfo(srcName)));
    } else {
      // Date and time in a fixed format; the column is wider than the text so it does not touch the scrollbar.
      p->setPen(textDim);
      p->drawText(r.adjusted(10, 0, -4, 0), Qt::AlignVCenter | Qt::AlignLeft,
                  dateText(fs_->lastModified(srcName)));
    }
    p->restore();
  }

private:
  const FileSystemPane *pane_;
  const QSortFilterProxyModel *proxy_;
  const QFileSystemModel *fs_;
};

FileSystemPane::FileSystemPane(QWidget *parent) : QFrame(parent) {
  setObjectName(QStringLiteral("Surface"));
  sizePool_.setMaxThreadCount(1);
  auto *paneModel = new PaneModel(this); // scans the file system in its own thread + inotify
  model_ = paneModel;
  const auto applyFilter = [this] {
    QDir::Filters f = QDir::AllEntries | QDir::NoDotAndDotDot;
    if (Settings::instance().flag(QStringLiteral("files/showHidden"))) {
      f |= QDir::Hidden;
    }
    model_->setFilter(f);
  };
  applyFilter();
  connect(&Settings::instance(), &Settings::changed, this, [this, applyFilter](const QString &key) {
    if (key == QLatin1String("files/showHidden")) {
      applyFilter();
    } else if (key == QLatin1String("files/dateFormat")) {
      view()->viewport()->update();
    } else if (key == QLatin1String("files/gitStatus")) {
      refreshGit();
    } else if (key == QLatin1String("view/iconSize") || key == QLatin1String("view/listStyle") ||
               key == QLatin1String("view/thumbnails")) {
      applyViewOptions();
    }
  });
  model_->setNameFilterDisables(false);
  model_->setReadOnly(false); // needed for rename, mkdir and the Drag and Drop flags
  model_->setOption(QFileSystemModel::DontUseCustomDirectoryIcons);
  static LightIcons lightIcons; // the model does not own its provider
  model_->setIconProvider(&lightIcons);

  proxy_ = new PaneProxy(this);
  proxy_->setSourceModel(model_);
  proxy_->setDynamicSortFilter(true);

  // Files dropped on the pane: drop what makes no sense (already in this folder, a folder into itself)
  // and hand the rest to the window, which queues the job. If there is nothing to do, stay silent.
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

  summaryTimer_ = new QTimer(this); // coalesces frequent status updates
  summaryTimer_->setSingleShot(true);
  summaryTimer_->setInterval(60);
  connect(summaryTimer_, &QTimer::timeout, this, &FileSystemPane::updateSummary);

  auto *delegate = new FileDelegate(this, proxy_, model_);
  tree_ = new QTreeView;
  grid_ = new QListView;
  tree_->setModel(proxy_);
  grid_->setModel(proxy_);
  tree_->setItemDelegate(delegate);
  grid_->setItemDelegate(new DimDelegate(cutPaths_, copiedPaths_, this));
  tree_->setRootIsDecorated(false);
  tree_->setUniformRowHeights(true);
  tree_->setItemsExpandable(false);
  tree_->setVerticalScrollMode(QAbstractItemView::ScrollPerPixel); // the rubber band works in pixels
  tree_->setSortingEnabled(true);
  tree_->sortByColumn(0, Qt::AscendingOrder);
  // A click on a column header is remembered for the folder that is open.
  connect(tree_->header(), &QHeaderView::sortIndicatorChanged, this, [this](int column, Qt::SortOrder order) {
    if (!applyingSort_) {
      rememberFolderSort(column, order);
    }
  });
  tree_->setMouseTracking(true);
  tree_->setSelectionMode(QAbstractItemView::ExtendedSelection);
  tree_->setSelectionBehavior(QAbstractItemView::SelectRows);
  tree_->header()->setStretchLastSection(false);
  tree_->header()->setSectionResizeMode(0, QHeaderView::Stretch);
  tree_->header()->setSectionResizeMode(1, QHeaderView::Fixed); // Size
  tree_->header()->setSectionResizeMode(3, QHeaderView::Fixed); // Date Modified
  tree_->header()->resizeSection(1, 100);
  tree_->header()->resizeSection(3, 168);
  tree_->setColumnHidden(2, true); // "Type" of the model: shown as the access rights when Settings ask for it
  tree_->header()->setSectionResizeMode(2, QHeaderView::Fixed);
  tree_->header()->resizeSection(2, 96);
  connect(&Settings::instance(), &Settings::changed, this, [this](const QString &key) {
    if (key == QLatin1String("files/permissions")) {
      applyViewOptions();
      updateSummary();
      tree_->viewport()->update();
    }
  });
  grid_->setViewMode(QListView::IconMode);
  grid_->setMovement(QListView::Static); // in icon mode items "float" by default; we need real Drag and Drop
  grid_->setResizeMode(QListView::Adjust);
  grid_->setGridSize({96, 84});
  grid_->setIconSize({40, 40});
  applyViewOptions();
  grid_->setWordWrap(true);
  grid_->setMouseTracking(true);
  grid_->setSelectionMode(QAbstractItemView::ExtendedSelection);

  const QList<QAbstractItemView *> views{tree_, grid_};
  for (QAbstractItemView *v : views) {
    v->setFrameShape(QFrame::NoFrame);
    // Otherwise a double click and any letter start editing (breaks opening and the vim keys).
    // Renaming is started manually only: F2 -> renameCurrent().
    v->setEditTriggers(QAbstractItemView::NoEditTriggers);
    // Drag and Drop: drag files out and accept them. Copy by default,
    // Shift = move, Ctrl+Shift = link (Qt does this itself based on the modifiers).
    v->setDragDropMode(QAbstractItemView::DragDrop);
    v->setDefaultDropAction(Qt::CopyAction);
    v->setDropIndicatorShown(true);
    v->installEventFilter(this);
    v->viewport()->installEventFilter(this); // the context menu event arrives at the viewport
    connect(v, &QAbstractItemView::activated, this, &FileSystemPane::openIndex);
    connect(v, &QAbstractItemView::clicked, this, [this](const QModelIndex &i) {
      if (not Settings::instance().flag(QStringLiteral("files/singleClick")) || pickerMode_ ||
          (QGuiApplication::keyboardModifiers() & (Qt::ControlModifier | Qt::ShiftModifier)) != 0) {
        return;
      }
      const QString p = pathAt(i);
      if (not p.isEmpty()) {
        clickOpened_.start();
        activatePath(p, isDirAt(i));
      }
    });
    connect(v->selectionModel(), &QItemSelectionModel::currentChanged, this, [this](const QModelIndex &c) {
      if (c.isValid()) {
        emit currentFileChanged(pathAt(c));
      }
    });
    connect(v->selectionModel(), &QItemSelectionModel::selectionChanged, this, [this] { summaryTimer_->start(); });
  }

  // Rubber-band selection of the list: the rectangle is drawn by BandWidget; while the mouse is outside
  // the viewport a timer scrolls the list.
  band_ = new BandWidget(tree_->viewport());
  bandTimer_ = new QTimer(this);
  bandTimer_->setInterval(30);
  connect(bandTimer_, &QTimer::timeout, this, [this] {
    if (!bandPressed_) {
      return;
    }
    const QPoint p = tree_->viewport()->mapFromGlobal(QCursor::pos());
    QScrollBar *sb = tree_->verticalScrollBar();
    const int h = tree_->viewport()->height();
    if (p.y() < 0) {
      sb->setValue(sb->value() + p.y() / 2 - 2);
    } else if (p.y() > h) {
      sb->setValue(sb->value() + (p.y() - h) / 2 + 2);
    }
    updateBand(p);
  });

  stack_ = new QStackedWidget;
  stack_->addWidget(tree_);
  stack_->addWidget(grid_);

  // Search results page (index 2): a flat list fed by the search engine.
  resultModel_ = new ResultModel(this);
  resultDelegate_ = new ResultDelegate(this);
  results_ = new QListView;
  results_->setModel(resultModel_);
  results_->setItemDelegate(resultDelegate_);
  results_->setFrameShape(QFrame::NoFrame);
  results_->setUniformItemSizes(true);
  results_->setMouseTracking(true);
  results_->setEditTriggers(QAbstractItemView::NoEditTriggers);
  results_->setSelectionMode(QAbstractItemView::SingleSelection);
  results_->installEventFilter(this);
  connect(results_, &QAbstractItemView::activated, this, [this](const QModelIndex &i) { openResult(i, false); });
  stack_->addWidget(results_);

  // An archive shown as a folder (page 3). The pane keeps the virtual path "<archive>/<path inside>".
  archive_ = new ArchiveView;
  stack_->addWidget(archive_);
  connect(archive_, &ArchiveView::navigated, this, [this](const QString &vp) {
    path_ = vp;
    crumbs_->setPath(vp);
    emit pathChanged(vp);
  });
  connect(archive_, &ArchiveView::upRequested, this, [this] { goUp(); });
  connect(archive_, &ArchiveView::openFile, this, [this](const QString &inner) {
    emit archiveAction(QStringLiteral("open-entry"), QStringList{archive_->archive()}, inner);
  });
  connect(archive_, &ArchiveView::contextMenu, this, &FileSystemPane::showArchiveMenu);
  connect(archive_, &ArchiveView::summary, this, &FileSystemPane::summaryChanged);
  connect(archive_, &ArchiveView::focused, this, [this] { emit activated(this); });

  crumbs_ = new BreadcrumbBar;
  connect(crumbs_, &BreadcrumbBar::openInNewTabRequested, this, &FileSystemPane::openInNewTabRequested);
  connect(crumbs_, &BreadcrumbBar::openInOtherPaneRequested, this, &FileSystemPane::openInOtherPaneRequested);
  connect(crumbs_, &BreadcrumbBar::pathActivated, this, &FileSystemPane::setPath);
  connect(crumbs_, &BreadcrumbBar::editFinished, this, &FileSystemPane::focusView);
  branch_ = new QLabel;
  branch_->setStyleSheet(QStringLiteral("color:%1;").arg(mango::theme::accent.name()));
  filter_ = new QLineEdit;
  filter_->setPlaceholderText(tr("Search"));
  filter_->hide();
  filter_->installEventFilter(this);
  connect(filter_, &QLineEdit::textChanged, this, &FileSystemPane::onSearchTextChanged);

  auto *top = new QHBoxLayout;
  top->setContentsMargins(0, 0, 8, 0);
  top->addWidget(crumbs_, 1);
  top->addWidget(branch_);
  auto *l = new QVBoxLayout(this);
  l->setContentsMargins(4, 4, 4, 4);
  l->setSpacing(4);
  l->addLayout(top);

  // The trash: the buttons for what a plain list cannot do. Shown only while the trash folder is open.
  trashBar_ = new QWidget;
  auto *tb = new QHBoxLayout(trashBar_);
  tb->setContentsMargins(4, 0, 4, 0);
  tb->setSpacing(6);
  auto *tbLabel = new QLabel(tr("Trash"));
  tbLabel->setStyleSheet(QStringLiteral("color:%1;").arg(mango::theme::textDim.name()));
  restoreBtn_ = new QPushButton(tr("Restore"));
  deleteBtn_ = new QPushButton(tr("Delete permanently"));
  for (QPushButton *b : {restoreBtn_, deleteBtn_}) {
    b->setFocusPolicy(Qt::NoFocus); // the focus stays in the list
  }
  // The buttons first make this pane the active one: in the dual mode the window acts on the active pane.
  connect(restoreBtn_, &QPushButton::clicked, this, [this] {
    emit activated(this);
    emit restoreRequested();
  });
  // One button: the selected items go for good; with nothing selected the whole trash is emptied.
  connect(deleteBtn_, &QPushButton::clicked, this, [this] {
    emit activated(this);
    if (view()->selectionModel()->hasSelection()) {
      emit deleteRequested(true);
    } else {
      emit emptyTrashRequested();
    }
  });
  tb->addWidget(tbLabel);
  tb->addStretch(1);
  tb->addWidget(restoreBtn_);
  tb->addWidget(deleteBtn_);
  trashBar_->hide();
  l->addWidget(trashBar_);
  l->addWidget(stack_, 1);
  l->addWidget(filter_);

  connect(&gitWatcher_, &QFutureWatcher<GitInfo>::finished, this, [this] {
  if (gitPath_ != path_) {
    refreshGit(); // the folder changed while git was running
    return;
  }
  const GitInfo gi = gitWatcher_.result();
  git_ = gi.status;
  branch_->setText(gi.branch.isEmpty() ? QString() : QStringLiteral(" ") + gi.branch);
  view()->viewport()->update();
});
  connect(model_, &QFileSystemModel::directoryLoaded, this, [this](const QString &d) {
    if (d == path_) {
      sizesDirty_ = true;
      bgTimer_->start();
      summaryTimer_->start();
      // Final attempt to restore the position: the directory is loaded and sorted.
      QTimer::singleShot(0, this, [this] { tryRestore(true); });
    }
  });
  connect(proxy_, &QAbstractItemModel::rowsInserted, this, [this] { summaryTimer_->start(); });
  connect(proxy_, &QAbstractItemModel::rowsRemoved, this, [this] { summaryTimer_->start(); });
  if (traceNav()) {
    connect(proxy_, &QAbstractItemModel::rowsInserted, this, [] {
      if (!g_navRows) {
        g_navRows = true;
        navLog(QStringLiteral("first rows"));
      }
    });
    connect(model_, &QFileSystemModel::directoryLoaded, this, [this](const QString &d) {
      if (d == path_) {
        navLog(QStringLiteral("loaded, %1 items").arg(proxy_->rowCount(view()->rootIndex())));
      }
    });
    static bool dogStarted = false; // one watchdog for all panes: how long the window did not respond
    if (!dogStarted) {
      dogStarted = true;
      auto *dog = new QTimer(qApp);
      static QElapsedTimer clock;
      static qint64 prev = 0;
      clock.start();
      dog->setInterval(20);
      connect(dog, &QTimer::timeout, dog, [] {
        const qint64 now = clock.elapsed();
        const qint64 gap = now - prev;
        prev = now;
        if (gap > 120) {
          qInfo().noquote() << QStringLiteral("[gui] no response for %1 ms (%2 ms after opening %3)")
                                   .arg(gap)
                                   .arg(g_navClock.isValid() ? g_navClock.elapsed() : 0)
                                   .arg(g_navPath);
        }
      });
      dog->start();
    }
  }

  // Items cut with Ctrl+X are drawn dimmed until they are pasted or the clipboard changes.
  connect(QGuiApplication::clipboard(), &QClipboard::dataChanged, this, &FileSystemPane::refreshCutMarks);
  bgTimer_ = new QTimer(this);
  bgTimer_->setSingleShot(true);
  bgTimer_->setInterval(150);
  connect(bgTimer_, &QTimer::timeout, this, &FileSystemPane::runBackground);
  refreshCutMarks();
}

FileSystemPane::~FileSystemPane() {
  search_.reset(); // joins the search thread
  index_.reset();  // stops the crawl threads
  ++scanGen_;      // cancel the current size scan
  sizePool_.waitForDone(); // the worker thread must not outlive the pane
}

QAbstractItemView *FileSystemPane::view() const {
  return gridMode_ ? static_cast<QAbstractItemView *>(grid_) : static_cast<QAbstractItemView *>(tree_);
}

QString FileSystemPane::pathAt(const QModelIndex &viewIdx) const {
  return viewIdx.isValid() ? model_->filePath(proxy_->mapToSource(viewIdx)) : QString();
}

bool FileSystemPane::isDirAt(const QModelIndex &viewIdx) const {
  return viewIdx.isValid() && model_->isDir(proxy_->mapToSource(viewIdx));
}

QModelIndex FileSystemPane::viewIndexOf(const QString &path) const {
  const QModelIndex src = model_->index(path);
  return src.isValid() ? proxy_->mapFromSource(src) : QModelIndex();
}

// Reads the clipboard: if it holds a "cut" (the gnome-copied-files format with the first line "cut"),
// the paths are remembered and drawn dimmed.
void FileSystemPane::refreshCutMarks() {
  QSet<QString> cut;
  QSet<QString> copied;
  const QMimeData *md = QGuiApplication::clipboard()->mimeData();
  if (md != nullptr && md->hasUrls()) {
    const bool isCut = QString::fromUtf8(md->data(kGnomeCopied)).startsWith(QLatin1String("cut"));
    for (const QUrl &u : md->urls()) {
      if (u.isLocalFile()) {
        (isCut ? cut : copied).insert(u.toLocalFile());
      }
    }
  }
  if (cut != cutPaths_ || copied != copiedPaths_) {
    cutPaths_ = cut;
    copiedPaths_ = copied;
    tree_->viewport()->update();
    grid_->viewport()->update();
  }
}

// What to select in newPath after moving there from oldPath.
// If newPath is an ancestor of oldPath, it is the subdirectory we came out of.
// Otherwise it is the item that was selected in newPath on the previous visit.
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
  if (dir.startsWith(QLatin1String("tag:"))) { // a tag from the sidebar or the palette: the files that have it
    showTag(dir.mid(4));
    return;
  }
  mango::archive::Split sp;
  if (mango::archive::splitVirtual(dir, &sp)) { // a path inside an archive (or the archive file itself)
    openArchive(sp.archive, sp.inner);
    return;
  }
  if (!QFileInfo(dir).isDir()) {
    return;
  }
  if (inArchive()) {
    leaveArchive(); // a normal folder: back to the file list (path_ still holds the archive path: it selects the archive)
  }
  const QString newPath = QDir::cleanPath(dir);
  const QString oldPath = path_;
  pendingSelect_.clear();
  if (!oldPath.isEmpty() && oldPath != newPath) {
    const QString cur = currentFile();
    if (!cur.isEmpty()) {
      lastChild_.insert(oldPath, cur); // remember where we were when leaving the folder
    }
    pendingSelect_ = restoreTargetFor(newPath, oldPath);
  }
  if (traceNav()) {
    g_navClock.start();
    g_navPath = newPath;
    g_navRows = false;
    navLog(QStringLiteral("setPath"));
  }
  ++scanGen_; // cancel the size scan of the previous folder
  finishBand();
  selectFirst = pendingSelect_.isEmpty(); // first visit: take the first item
  markMode_ = false;
  visualMode_ = false;
  path_ = newPath;
  closeSearch(false); // a search belongs to the folder it was started in
  const QModelIndex root = proxy_->mapFromSource(model_->setRootPath(path_));
  tree_->setRootIndex(root);
  grid_->setRootIndex(root);
  crumbs_->setPath(path_);
  trashBar_->setVisible(inTrash());
  applyFolderSort();
  git_.clear();
  gitDirty_ = true;
  bgTimer_->start();
  summaryTimer_->start();
  emit pathChanged(path_);
  if (traceNav()) {
    navLog(QStringLiteral("setPath returned"));
  }
  // directoryLoaded may not arrive for directories that are already loaded: try right away.
  QTimer::singleShot(0, this, [this] { tryRestore(false); });
}

// F5: read the folder again. QFileSystemModel has no refresh and misses changes on network, FUSE and cloud
// mounts, so the model is replaced by a new one; the selection comes back when the folder is loaded.
void FileSystemPane::reload() {
  if (inArchive() || path_.startsWith(QLatin1String("tag:"))) {
    setPath(path_); // an archive or a tag is listed again
    return;
  }
  const QString cur = currentFile();
  QFileSystemModel *old = model_;
  auto *fresh = new PaneModel(this);
  fresh->setFilter(old->filter());
  fresh->setNameFilters(old->nameFilters());
  fresh->setNameFilterDisables(false);
  fresh->setReadOnly(false);
  fresh->setOption(QFileSystemModel::DontUseCustomDirectoryIcons);
  fresh->setIconProvider(old->iconProvider());
  fresh->onDrop = static_cast<PaneModel *>(old)->onDrop;
  connect(fresh, &QFileSystemModel::directoryLoaded, this, [this](const QString &d) {
    if (d == path_) {
      sizesDirty_ = true;
      bgTimer_->start();
      summaryTimer_->start();
      QTimer::singleShot(0, this, [this] { tryRestore(true); });
    }
  });
  ++scanGen_; // cancel the size scan of the old model
  proxy_->setSourceModel(fresh);
  model_ = fresh;
  static_cast<FileDelegate *>(tree_->itemDelegate())->setModel(fresh);
  old->deleteLater();
  pendingSelect_ = cur;
  selectFirst = cur.isEmpty();
  const QModelIndex root = proxy_->mapFromSource(model_->setRootPath(path_));
  tree_->setRootIndex(root);
  grid_->setRootIndex(root);
  applyFolderSort();
  git_.clear();
  gitDirty_ = true;
  sizesDirty_ = true;
  bgTimer_->start();
  summaryTimer_->start();
  QTimer::singleShot(0, this, [this] { tryRestore(false); });
}

// A folder chosen in the picker of Ebony (the same card as the portal file chooser), not in a system dialog.
static QString pickFolder(QWidget *parent, const QString &title, const QString &start) {
  PickerOptions o;
  o.kind = PickerOptions::Kind::Open;
  o.title = title;
  o.directory = true;
  o.currentFolder = start;
  PickerDialog dlg(o, parent);
  if (dlg.exec() != QDialog::Accepted || dlg.chosen().isEmpty()) {
    return QString();
  }
  return dlg.chosen().first();
}

void FileSystemPane::extractTo(const QStringList &archives) {
  const QString dest = pickFolder(this, tr("Extract to…"), path_);
  if (!dest.isEmpty()) {
    emit archiveAction(QStringLiteral("extract-to"), archives, QDir::cleanPath(dest));
  }
}

void FileSystemPane::revealPath(const QString &path) {
  setPath(QFileInfo(path).absolutePath());
  pendingSelect_ = path; // selected and scrolled into view once the folder is shown
}

// Selects and centers pendingSelect_ once the item is already in the model.
// final=true is the last attempt (after directoryLoaded): the target is dropped in any case.
void FileSystemPane::tryRestore(bool final) {
  const QModelIndex root = view()->rootIndex();
  if (pendingSelect_.isEmpty()) {
    if (!selectFirst) {
      return;
    }
    if (proxy_->rowCount(root) > 0) {
      view()->setCurrentIndex(proxy_->index(0, 0, root));
      view()->scrollToTop();
      selectFirst = false;
    } else if (final) {
      selectFirst = false; // an empty folder
    }
    return;
  }
  selectFirst = false;
  const QModelIndex idx = viewIndexOf(pendingSelect_);
  const bool ok = idx.isValid() && idx.parent() == root && proxy_->rowCount(root) > 0;
  if (ok) {
    view()->setCurrentIndex(idx);
    view()->scrollTo(idx, QAbstractItemView::PositionAtCenter);
  }
  if (ok || final) {
    pendingSelect_.clear();
  }
}

void FileSystemPane::refreshGit() {
  if (!Settings::instance().flag(QStringLiteral("files/gitStatus"))) {
    git_.clear();
    branch_->clear();
    view()->viewport()->update();
    return;
  }
  if (gitWatcher_.isRunning()) {
    return; // coalesce: the finished handler starts a new query if the folder changed
  }
  gitPath_ = path_;
  gitWatcher_.setFuture(QtConcurrent::run(queryGit, path_));
}

// Background computation of folder sizes for the current directory (one thread, cancellable).
// Results are cached in dirSizes_; until a value is known the delegate draws "…".
// Background computation of folder sizes for the current directory (one thread, cancellable).
// Results are cached in dirSizes_; until a value is known the delegate draws "…".
void FileSystemPane::scanDirSizes() {
  const int gen = ++scanGen_;
  QStringList dirs;
  const QModelIndex root = view()->rootIndex();
  const int rows = proxy_->rowCount(root);
  for (int r = 0; r < rows; ++r) {
    const QModelIndex i = proxy_->index(r, 0, root);
    if (isDirAt(i)) {
      dirs << pathAt(i);
    }
  }
  if (dirs.isEmpty()) {
    return;
  }
  // QThreadPool::start: no result is needed, hence no QFuture (QtConcurrent::run is nodiscard).
  sizePool_.start([this, dirs, gen] {
#ifdef __linux__
    // A background job: the lowest CPU priority and idle I/O priority, so that it does not slow down the
    // listing, sorting and drawing of the folder you are looking at.
    setpriority(PRIO_PROCESS, static_cast<id_t>(syscall(SYS_gettid)), 19);
    syscall(SYS_ioprio_set, 1 /* IOPRIO_WHO_PROCESS */, 0, 3 << 13 /* IOPRIO_CLASS_IDLE */);
#endif
    const QSet<QString> mounts = mango::fsutil::remoteMounts(); // network and FUSE mounts are not crawled
    for (const QString &d : dirs) {
      if (scanGen_.load() != gen) {
        return;
      }
      const qint64 sz = dirSize(d, mounts, scanGen_, gen);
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

// Status line: number of items and the total size of the selected files (or the search summary).
void FileSystemPane::updateSummary() {
  updateTrashBar();
  if (inArchive()) { // the status line belongs to the archive view
    return;
  }
  if (searchActive_) {
    summary_ = searchSummary_;
    emit summaryChanged(summary_);
    return;
  }
  const int count = proxy_->rowCount(view()->rootIndex());
  int selected = 0;
  qint64 bytes = 0;
  QModelIndex lastSel;
  const QModelIndexList sel = view()->selectionModel()->selectedIndexes();
  for (const QModelIndex &i : sel) {
    if (i.column() != 0) {
      continue;
    }
    ++selected;
    lastSel = i;
    if (!isDirAt(i)) {
      bytes += model_->size(proxy_->mapToSource(i));
    }
  }
  summary_ = tr("Items: %1").arg(count);
  if (selected > 0) {
    summary_ += QStringLiteral(" · ") + tr("Selected: %1 (%2)").arg(selected).arg(mango::format::size(bytes));
  }
  if (selected == 1 && lastSel.isValid() &&
      Settings::instance().text(QStringLiteral("files/permissions")) == QLatin1String("statusbar")) {
    const QFileInfo fi = model_->fileInfo(proxy_->mapToSource(lastSel));
    summary_ += QStringLiteral(" · ") + permText(fi) + QStringLiteral(" (") + permOctal(fi) + QLatin1Char(')');
  }
  emit summaryChanged(summary_);
}

// Vim x: run the selected files like "./file" in their own folder. Only files with the execute bit.
void FileSystemPane::executeSelected() {
  if (inArchive()) {
    return;
  }
  QStringList run;
  for (const QString &p : selectedPaths()) {
    const QFileInfo fi(p);
    if (fi.isFile() && fi.isExecutable()) {
      run << fi.absoluteFilePath();
    }
  }
  if (run.isEmpty()) {
    emit message(tr("Nothing to run: the file has no execute permission"));
    return;
  }
  if (run.size() > 1 &&
      QMessageBox::question(this, tr("Run files"), tr("Run %1 files?").arg(run.size())) != QMessageBox::Yes) {
    return;
  }
  int failed = 0;
  for (const QString &p : run) {
    if (!QProcess::startDetached(p, {}, QFileInfo(p).absolutePath())) {
      ++failed;
    }
  }
  if (failed > 0) {
    emit message(tr("Could not start %1 of %2 files").arg(failed).arg(run.size()));
  } else if (run.size() == 1) {
    emit message(tr("Started: %1").arg(QFileInfo(run.first()).fileName()));
  } else {
    emit message(tr("Started %1 files").arg(run.size()));
  }
}

void FileSystemPane::goUp() {
  if (inArchive()) { // up inside the archive; at its root: to the folder that contains it
    if (!archive_->goUp()) {
      setPath(QFileInfo(archive_->archive()).absolutePath());
    }
    return;
  }
  setPath(QFileInfo(path_).dir().absolutePath());
}

QString FileSystemPane::currentFile() const {
  if (inArchive()) { // the hidden file list must not be acted on
    return {};
  } return pathAt(view()->currentIndex()); }

QStringList FileSystemPane::selectedPaths() const {
  if (inArchive()) { // copy, cut and delete do not touch an archive
    return {};
  }
  QStringList out;
  const QModelIndexList sel = view()->selectionModel()->selectedIndexes();
  for (const QModelIndex &i : sel) {
    if (i.column() == 0) {
      out << pathAt(i);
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
  closeSearch(false); // the new folder has to be visible in the normal list
  QString name = tr("New folder");
  const QDir d(path_);
  for (int n = 2; d.exists(name); ++n) {
    name = tr("New folder %1").arg(n);
  }
  const QModelIndex idx = model_->mkdir(model_->index(path_), name);
  if (!idx.isValid()) {
    return;
  }
  // The proxy learns about the new row a bit later: start the editor as soon as the item shows up.
  renameWhenVisible(d.filePath(name), 40);
}

// New empty file with a unique name. The model learns about it through inotify with a small delay,
// so the rename editor is started as soon as the item appears in the list.
void FileSystemPane::newFile() {
  closeSearch(false); // the new file has to be visible in the normal list
  const QDir d(path_);
  QString name = tr("New file");
  for (int n = 2; d.exists(name); ++n) {
    name = tr("New file %1").arg(n);
  }
  QFile f(d.filePath(name));
  if (!f.open(QIODevice::WriteOnly | QIODevice::NewOnly)) {
    emit message(tr("Could not create file: %1").arg(f.errorString()));
    return;
  }
  f.close();
  renameWhenVisible(d.filePath(name), 40);
}

void FileSystemPane::renameWhenVisible(const QString &path, int attempts) {
  const QModelIndex idx = viewIndexOf(path);
  if (idx.isValid() && idx.parent() == view()->rootIndex()) {
    const QModelIndex name = idx.siblingAtColumn(0);
    view()->setCurrentIndex(name);
    view()->scrollTo(name);
    view()->edit(name);
    return;
  }
  if (attempts > 0) { // up to ~2 seconds
    QTimer::singleShot(50, this, [this, path, attempts] { renameWhenVisible(path, attempts - 1); });
  }
}

void FileSystemPane::selectAllItems() {
  view()->selectAll();
  view()->setFocus();
}

void FileSystemPane::showProperties(const QStringList &paths) {
  QStringList list = paths.isEmpty() ? selectedPaths() : paths;
  if (list.isEmpty()) {
    list << path_;
  }
  QWidget *host = window();
  delete host->findChild<InfoPanel *>(QString(), Qt::FindDirectChildrenOnly); // one card at a time
  auto *panel = new InfoPanel(list, host); // owned by the window, deletes itself when closed
  connect(panel, &InfoPanel::closed, this, &FileSystemPane::focusView);
}

// "Copy to..." / "Move to...": choose a folder, the operation goes through the same queue as Drag and Drop
// (conflicts, progress, cancel).
void FileSystemPane::transferTo(bool move) {
  const QStringList sel = selectedPaths();
  if (sel.isEmpty()) {
    return;
  }
  const QString dest = pickFolder(this, move ? tr("Move to…") : tr("Copy to…"), path_);
  if (dest.isEmpty()) {
    return;
  }
  const QString d = QDir::cleanPath(dest);
  QStringList ok;
  for (const QString &raw : sel) {
    const QString p = QDir::cleanPath(raw);
    const QFileInfo fi(p);
    if (move && fi.absolutePath() == d) {
      continue; // already there
    }
    if (fi.isDir() && (d == p || d.startsWith(p + QLatin1Char('/')))) {
      continue; // a folder into itself
    }
    ok << p;
  }
  if (ok.isEmpty()) {
    emit message(tr("Nothing to do"));
    return;
  }
  emit dropRequested(ok, d, static_cast<int>(move ? Qt::MoveAction : Qt::CopyAction));
}

void FileSystemPane::chooseApplication(const QStringList &paths) {
  if (paths.isEmpty()) {
    return;
  }
  const QString exe = QFileDialog::getOpenFileName(this, tr("Choose application"), QStringLiteral("/usr/bin"));
  if (exe.isEmpty()) {
    return;
  }
  if (!QProcess::startDetached(exe, paths, QFileInfo(paths.first()).absolutePath())) {
    emit message(tr("Could not start %1").arg(exe));
  }
}

void FileSystemPane::openIndex(const QModelIndex &i) {
  if (clickOpened_.isValid() && clickOpened_.elapsed() < QGuiApplication::styleHints()->mouseDoubleClickInterval()) {
    return; // the second click of a double click: a single click has already opened the item
  }
  const QString p = pathAt(i);
  if (!p.isEmpty()) {
    activatePath(p, isDirAt(i));
  }
}

// A file opens in the application chosen for its type; the system (and its portal) is asked only when none is.
static void openInDefaultApp(const QString &path) {
  const mango::apps::App app = mango::apps::defaultFor(QMimeDatabase().mimeTypeForFile(path).name());
  if (!app.id.isEmpty() && mango::apps::launch(app, QStringList{path})) {
    return;
  }
  QDesktopServices::openUrl(QUrl::fromLocalFile(path));
}

// A program: the execute bit plus an ELF header (an AppImage is one) or a "#!" line. The header is checked
// because on FAT and NTFS every file has the execute bit.
static bool isProgram(const QString &path) {
  const QFileInfo fi(path);
  if (!fi.isFile() || !fi.isExecutable()) {
    return false;
  }
  QFile f(path);
  if (!f.open(QIODevice::ReadOnly)) {
    return false;
  }
  const QByteArray head = f.read(4);
  return head.startsWith("\x7f" "ELF") || head.startsWith("#!");
}

// A folder is entered. An archive is opened like a folder (a temporary extracted copy); "Open with" and the
// "Archive" menu still open it in another program. Anything else goes to the default application.
void FileSystemPane::activatePath(const QString &path, bool isDir) {
  if (pickerMode_ && !isDir) { // in a chooser a file is picked, never opened (an archive included)
    emit pickActivated(path);
    return;
  }
  if (isDir) {
    setPath(path);
  } else if (mango::archive::isArchive(path) &&
             QSettings().value(QStringLiteral("archives/openInside"), true).toBool()) {
    setPath(path); // the archive opens as a folder
  } else if (!inTrash() && isProgram(path)) {
    const QString mode = Settings::instance().text(QStringLiteral("files/openExecutable"));
    if (mode == QLatin1String("open")) {
      openInDefaultApp(path);
      return;
    }
    const auto start = [this, path] {
      const QFileInfo fi(path);
      if (QProcess::startDetached(fi.absoluteFilePath(), {}, fi.absolutePath())) {
        emit message(tr("Started: %1").arg(fi.fileName()));
      } else {
        emit message(tr("Could not start: %1").arg(fi.fileName()));
      }
    };
    if (mode == QLatin1String("ask")) {
      emit askRequested(tr("Run \"%1\"?").arg(QFileInfo(path).fileName()), tr("Run"), start);
    } else {
      start();
    }
  } else {
    openInDefaultApp(path);
  }
}

void FileSystemPane::setCompact(bool on) {
  compact_ = on;
  applyViewOptions();
}

void FileSystemPane::applyViewOptions() {
  const Settings &st = Settings::instance();
  const QString size = st.text(QStringLiteral("view/iconSize"));
  int side = 40;
  int baseW = 100;
  if (size == QLatin1String("small")) {
    side = 24;
    baseW = 88;
  } else if (size == QLatin1String("large")) {
    side = 64;
    baseW = 128;
  }
  // A cell: the icon and two lines of the name (with the margins of the delegate).
  const QFontMetrics fm(scaledFont(grid_->font()));
  const int cellH = 4 + 4 + side + 5 + 2 * fm.lineSpacing() + 6;
  const int cellW = qRound(baseW * fontScale());
  grid_->setIconSize(QSize(side, side));
  grid_->setGridSize(QSize(cellW, cellH));
  const bool hide = compact_ || st.text(QStringLiteral("view/listStyle")) == QLatin1String("names");
  tree_->setColumnHidden(1, hide); // Size
  tree_->setColumnHidden(3, hide); // Date Modified
  tree_->setColumnHidden(2, hide || st.text(QStringLiteral("files/permissions")) != QLatin1String("list")); // access
  // The row height depends on the icon size: lay the rows out again when it changes.
  const int listSide = listIconSide();
  if (tree_->property("listSide").toInt() != listSide) {
    tree_->setProperty("listSide", listSide);
    tree_->setUniformRowHeights(false);
    tree_->doItemsLayout();
    tree_->setUniformRowHeights(true);
    tree_->doItemsLayout();
  }
  tree_->viewport()->update();
  grid_->viewport()->update();
}

void FileSystemPane::setGridMode(bool on) {
  gridMode_ = on;
  if (!searchActive_) {
    if (!inArchive()) {
      stack_->setCurrentIndex(on ? 1 : 0);
    }
  }
  summaryTimer_->start();
}

void FileSystemPane::setVimMode(bool on) {
  vimMode_ = on;
  vimCount_ = 0;
  vimPending_ = QChar();
  if (!on) {
    markMode_ = false;
    visualMode_ = false;
  }
  applyVimLook(tree_, grid_, vimMode_, vimMode_ && !markMode_ && !visualMode_);
}

void FileSystemPane::vimStatus() {
  applyVimLook(tree_, grid_, vimMode_, vimMode_ && !markMode_ && !visualMode_);
  QString s = QStringLiteral("VIM");
  if (visualMode_) {
    s += QStringLiteral(" · VISUAL");
  } else if (markMode_) {
    s += QStringLiteral(" · MARK");
  }
  if (vimCount_ > 0 || !vimPending_.isNull()) {
    s += QStringLiteral(" · ") + (vimCount_ > 0 ? QString::number(vimCount_) : QString()) + vimPending_;
  }
  emit vimStateChanged(s);
}

void FileSystemPane::setActive(bool on) {
  if (property("active").toBool() == on) {
    return;
  }
  setProperty("active", on);
  style()->unpolish(this); // re-read the QSS for the dynamic property
  style()->polish(this);
  update();
}

void FileSystemPane::showEvent(QShowEvent *e) {
  QFrame::showEvent(e);
  if (path_.isEmpty()) {
    setPath(QDir::homePath()); // the first time the pane is shown
    return;
  }
  bgTimer_->start();
}

// A hidden pane (the right area before the dual mode, background tabs) does no background work;
// showEvent() starts it when the pane appears. Everything runs after the first frame.
void FileSystemPane::runBackground() {
  if (!isVisible()) {
    return;
  }
  if (gitDirty_) {
    gitDirty_ = false;
    refreshGit();
  }
  if (sizesDirty_) {
    sizesDirty_ = false;
    scanDirSizes();
  }
}
void FileSystemPane::focusView() {
  if (inArchive()) {
    archive_->view()->setFocus();
    return;
  }
  view()->setFocus();
}
void FileSystemPane::sendKey(int key) {
  QKeyEvent press(QEvent::KeyPress, key, Qt::NoModifier);
  QCoreApplication::sendEvent(view(), &press);
}

// Moves the current item. A plain move would reduce the selection to the new item, so the marks are put back
// (mark mode) or the selection becomes the rows between the anchor and the new item (visual mode).
void FileSystemPane::stepCursor(int key) {
  QItemSelectionModel *sm = view()->selectionModel();
  const QItemSelection saved = sm->selection();
  sendKey(key);
  if (visualMode_ && visualAnchor_.isValid()) {
    const QModelIndex cur = view()->currentIndex();
    const QModelIndex root = view()->rootIndex();
    if (cur.isValid()) {
      const int a = visualAnchor_.row();
      const int b = cur.row();
      sm->select(QItemSelection(proxy_->index(std::min(a, b), 0, root),
                                proxy_->index(std::max(a, b), proxy_->columnCount(root) - 1, root)),
                 QItemSelectionModel::ClearAndSelect);
    }
  } else if (markMode_) {
    sm->select(saved, QItemSelectionModel::ClearAndSelect);
  }
}

// ---------- Rubber-band selection (list view) ----------

// The icon and the name of a row are the handle for dragging the file; the rest of the row (to the right
// of the name, and the Size and Date columns) is free space where a rubber band can be started.
bool FileSystemPane::inBlankZone(const QModelIndex &idx, const QPoint &pos) const {
  if (!idx.isValid() || idx.column() != 0) {
    return true;
  }
  const QRect r = tree_->visualRect(idx).adjusted(2, 1, -2, -1);
  const int nameEnd = r.left() + 8 + listIconSide() + 8 + QFontMetrics(scaledFont(tree_->font())).horizontalAdvance(idx.data().toString());
  return pos.x() > nameEnd + 4;
}

void FileSystemPane::finishBand() {
  bandPressed_ = false;
  bandActive_ = false;
  bandHitPath_.clear();
  bandBase_.clear();
  if (bandTimer_ != nullptr) {
    bandTimer_->stop();
  }
  if (band_ != nullptr) {
    band_->hide();
  }
}

// pos is in viewport coordinates. The anchor is kept in content coordinates, so it stays on the same
// place of the list while the list scrolls under the mouse.
void FileSystemPane::updateBand(const QPoint &pos) {
  QScrollBar *sb = tree_->verticalScrollBar();
  const int scroll = sb->value();
  const QPoint origin = bandOrigin_ - QPoint(0, scroll);
  if (!bandActive_) {
    if ((pos - origin).manhattanLength() < QGuiApplication::styleHints()->startDragDistance()) {
      return;
    }
    bandActive_ = true;
    bandTimer_->start();
  }
  band_->setGeometry(QRect(origin, pos).normalized().intersected(tree_->viewport()->rect()));
  band_->show();
  band_->raise();

  QItemSelection sel;
  const QAbstractItemModel *m = tree_->model();
  const QModelIndex root = tree_->rootIndex();
  const int rows = m->rowCount(root);
  if (rows > 0) {
    const int rowH = std::max(1, tree_->visualRect(m->index(0, 0, root)).height());
    const QRect rc = QRect(bandOrigin_, pos + QPoint(0, scroll)).normalized(); // content coordinates
    if (rc.top() < rows * rowH) { // a band that lies entirely below the last row selects nothing
      const int r0 = std::clamp(rc.top() / rowH, 0, rows - 1);
      const int r1 = std::clamp(rc.bottom() / rowH, 0, rows - 1);
      sel.select(m->index(r0, 0, root), m->index(r1, m->columnCount(root) - 1, root));
    }
  }
  QItemSelection total = bandBase_;
  total.merge(sel, QItemSelectionModel::Select);
  tree_->selectionModel()->select(total, QItemSelectionModel::ClearAndSelect);
}

bool FileSystemPane::handleBandEvent(QEvent *e) {
  switch (e->type()) {
  case QEvent::MouseButtonPress: {
    auto *me = static_cast<QMouseEvent *>(e);
    if (me->button() != Qt::LeftButton) {
      return false;
    }
    const QPoint pos = me->position().toPoint();
    const QModelIndex hit = tree_->indexAt(pos);
    if (!inBlankZone(hit, pos)) {
      return false; // icon or name: normal selection and file dragging
    }
    tree_->setFocus();
    bandPressed_ = true;
    bandActive_ = false;
    bandMods_ = me->modifiers();
    bandHitPath_ = hit.isValid() ? pathAt(hit) : QString();
    bandOrigin_ = pos + QPoint(0, tree_->verticalScrollBar()->value());
    bandBase_ = (bandMods_ & (Qt::ControlModifier | Qt::ShiftModifier)) ? tree_->selectionModel()->selection()
                                                                          : QItemSelection();
    return true;
  }
  case QEvent::MouseMove: {
    if (!bandPressed_) {
      return false;
    }
    updateBand(static_cast<QMouseEvent *>(e)->position().toPoint());
    return true;
  }
  case QEvent::MouseButtonRelease: {
    if (!bandPressed_) {
      return false;
    }
    const bool wasActive = bandActive_;
    const QString hitPath = bandHitPath_;
    const Qt::KeyboardModifiers mods = bandMods_;
    finishBand();
    if (!wasActive) {
      // A plain click: on a row it selects the row, on empty space it clears the selection.
      QItemSelectionModel *sm = tree_->selectionModel();
      const QModelIndex hit = hitPath.isEmpty() ? QModelIndex() : viewIndexOf(hitPath);
      if (hit.isValid()) {
        sm->select(hit, ((mods & Qt::ControlModifier) ? QItemSelectionModel::Toggle : QItemSelectionModel::ClearAndSelect) |
                            QItemSelectionModel::Rows);
        sm->setCurrentIndex(hit, QItemSelectionModel::NoUpdate);
      if (Settings::instance().flag(QStringLiteral("files/singleClick")) && not pickerMode_ &&
          (mods & (Qt::ControlModifier | Qt::ShiftModifier)) == 0) {
        clickOpened_.start();
        activatePath(hitPath, isDirAt(hit));
      }
      } else if (!(mods & (Qt::ControlModifier | Qt::ShiftModifier))) {
        sm->clearSelection();
      }
    }
    return true;
  }
  case QEvent::MouseButtonDblClick: {
    auto *me = static_cast<QMouseEvent *>(e);
    if (me->button() != Qt::LeftButton) {
      return false;
    }
    const QPoint pos = me->position().toPoint();
    const QModelIndex hit = tree_->indexAt(pos);
    if (hit.isValid() && inBlankZone(hit, pos)) {
      openIndex(hit); // the press was handled by the band, so the view would not recognize the double click
      return true;
    }
    return false;
  }
  default:
    return false;
  }
}

// ---------- Search ----------

void FileSystemPane::startFilter() { startSearch(); }

void FileSystemPane::startSearch() {
  if (inArchive() || pickerMode_) {
    return;
  }
  const QString folder = QFileInfo(path_).fileName().isEmpty() ? path_ : QFileInfo(path_).fileName();
  filter_->setPlaceholderText(tr("Search in %1").arg(folder));
  filter_->show();
  filter_->setFocus();
  filter_->selectAll();
}

// The files with a tag: a background walk of the home folder, the partial lists go to the results page.
void FileSystemPane::showTag(const QString &tag) {
  closeSearch(false);
  searchActive_ = true;
  filter_->setPlaceholderText(tr("Files tagged \"%1\"").arg(tag));
  filter_->show();
  stack_->setCurrentIndex(2);
  resultDelegate_->setQuery(QString());
  const QString root = QDir::homePath();
  const int gen = searchGen_;
  tagThread_ = std::jthread([this, gen, tag, root](std::stop_token st) {
    std::vector<mango::search::Result> found;
    QElapsedTimer clock;
    clock.start();
    qint64 lastPost = 0;
    std::uint64_t scanned = 0;
    const auto snapshot = [&](bool final) {
      mango::search::Snapshot s;
      s.top = found;
      s.scanned = scanned;
      s.matches = found.size();
      s.ms = static_cast<double>(clock.elapsed());
      s.crawlDone = final;
      s.final = final;
      return s;
    };
    const auto post = [this, gen](mango::search::Snapshot snap) {
      QMetaObject::invokeMethod(
          this,
          [this, gen, snap = std::move(snap)] {
            if (gen == searchGen_) {
              applySnapshot(snap);
            }
          },
          Qt::QueuedConnection);
    };
    mango::tags::find(root, tag, st, [&](const QString &path, bool isDir) {
      mango::search::Result r;
      r.path = path;
      r.name = path.mid(path.lastIndexOf(QLatin1Char('/')) + 1);
      const QString rel = QDir(root).relativeFilePath(path.left(path.lastIndexOf(QLatin1Char('/'))));
      r.dir = rel == QLatin1String(".") ? QString() : rel;
      r.isDir = isDir;
      found.push_back(std::move(r));
      if (clock.elapsed() - lastPost > 250) {
        lastPost = clock.elapsed();
        post(snapshot(false));
      }
    }, [&](std::uint64_t n) {
      scanned = n;
      if (clock.elapsed() - lastPost > 250) {
        lastPost = clock.elapsed();
        post(snapshot(false));
      }
    });
    if (!st.stop_requested()) {
      std::sort(found.begin(), found.end(), [](const auto &a, const auto &b) {
        return a.name.compare(b.name, Qt::CaseInsensitive) < 0;
      });
      post(snapshot(true));
    }
  });
}

// Leaves the search: stops the query and the crawl, drops the index and shows the normal list again.
void FileSystemPane::closeSearch(bool refocus) {
  ++searchGen_;
  tagThread_ = std::jthread();
  search_.reset();
  index_.reset();
  searchActive_ = false;
  resultModel_->setItems({});
  if (!filter_->text().isEmpty()) {
    const QSignalBlocker blocker(filter_);
    filter_->clear();
  }
  filter_->hide();
  stack_->setCurrentIndex(gridMode_ ? 1 : 0);
  summaryTimer_->start();
  if (refocus) {
    focusView();
  }
}

// Every change of the text starts a new query. The index of the folder is built once per search session
// (on the first keystroke) and reused by the following queries.
void FileSystemPane::onSearchTextChanged(const QString &text) {
  const QString q = text.trimmed();
  ++searchGen_;
  tagThread_ = std::jthread();
  search_.reset(); // cancels the previous query; it checks for cancellation between chunks, so this is quick
  if (q.isEmpty()) {
    searchActive_ = false;
    resultModel_->setItems({});
    stack_->setCurrentIndex(gridMode_ ? 1 : 0);
    summaryTimer_->start();
    return;
  }
  if (!index_ || index_->root() != QDir::cleanPath(path_)) {
    index_ = std::make_shared<mango::search::Index>(path_);
    index_->start();
  }
  searchActive_ = true;
  stack_->setCurrentIndex(2);
  resultDelegate_->setQuery(q);
  const int gen = searchGen_;
  search_ = std::make_unique<mango::search::Search>(
      index_, q, 300, [this, gen](const mango::search::Snapshot &snap) {
        // Called from the search thread: hand over to the GUI thread.
        QMetaObject::invokeMethod(
            this,
            [this, gen, snap] {
              if (gen == searchGen_) {
                applySnapshot(snap);
              }
            },
            Qt::QueuedConnection);
      });
}

void FileSystemPane::applySnapshot(const mango::search::Snapshot &snap) {
  const QModelIndex cur = results_->currentIndex();
  const QString keep = cur.isValid() ? cur.data(ResultModel::PathRole).toString() : QString();
  resultModel_->setItems(snap.top);
  int row = keep.isEmpty() ? -1 : resultModel_->rowOfPath(keep);
  if (row < 0 && resultModel_->rowCount() > 0) {
    row = 0;
  }
  if (row >= 0) {
    results_->setCurrentIndex(resultModel_->index(row));
  }
  const QLocale loc;
  QString s = (snap.top.empty() && snap.final)
                  ? tr("No results")
                  : tr("%1 results").arg(loc.toString(static_cast<qulonglong>(snap.matches)));
  s += QStringLiteral(" · ") + tr("%1 entries searched").arg(loc.toString(static_cast<qulonglong>(snap.scanned))) +
       QStringLiteral(" · ") + QString::number(snap.ms, 'f', snap.ms < 10.0 ? 1 : 0) + QStringLiteral(" ms");
  if (!snap.crawlDone) {
    s += QStringLiteral(" · ") + tr("indexing…");
  }
  searchSummary_ = s;
  summary_ = s;
  emit summaryChanged(summary_);
}

// Enter on a result: a folder is entered, a file is opened (the search stays open for the next one).
// Ctrl+Enter (reveal): the search closes and the item is shown selected in its own folder.
void FileSystemPane::openResult(const QModelIndex &idx, bool reveal) {
  if (!idx.isValid()) {
    return;
  }
  const QString path = idx.data(ResultModel::PathRole).toString();
  const bool isDir = idx.data(ResultModel::IsDirRole).toBool();
  if (!reveal && !isDir) {
    openInDefaultApp(path);
    return;
  }
  closeSearch(false);
  if (reveal) {
    setPath(QFileInfo(path).absolutePath());
    pendingSelect_ = path; // selected and scrolled into view once the folder is shown
  } else {
    setPath(path);
  }
  focusView();
}

// Context menu. A right click has already selected the item under the cursor (QAbstractItemView does that),
// so the actions work on the current selection, just like the keyboard shortcuts.
// Folder commands are always reachable: on empty space they are in the root of the menu, on an item they are
// in the "This folder" submenu (a long list may leave no empty space to click on).
// Context menu. A right click has already selected the item under the cursor (QAbstractItemView does that),
// so the actions work on the current selection, just like the keyboard shortcuts.
// Folder commands are always reachable: on empty space they are in the root of the menu, on an item they are
// in the "This folder" submenu (a long list may leave no empty space to click on).
void FileSystemPane::showContextMenu(const QPoint &viewportPos, const QPoint &globalPos) {
  if (pickerMode_) { // a chooser: only what does not touch the files
    QMenu pickerMenu(this);
    pickerMenu.setWindowFlags(pickerMenu.windowFlags() | Qt::FramelessWindowHint | Qt::NoDropShadowWindowHint);
    pickerMenu.setAttribute(Qt::WA_TranslucentBackground);
    pickerMenu.setStyleSheet((QStringLiteral("QMenu{background:%1;border:1px solid %2;border-radius:10px;padding:5px;}"
                                            "QMenu::item{padding:6px 22px 6px 12px;border-radius:6px;color:%3;}"
                                            "QMenu::item:selected{background:%2;}"
                                            "QMenu::separator{height:1px;background:%2;margin:5px 8px;}")
                                 .arg(mango::theme::surface.name(), mango::theme::elevated.name(),
                                      mango::theme::text.name())) + mango::theme::themeQss); // the [qss] of the theme goes last
    pickerMenu.addAction(tr("New folder"), this, [this] { newFolder(); });
    pickerMenu.exec(globalPos);
    return;
  }
  using namespace mango::theme;
  QAbstractItemView *v = view();
  const QModelIndex hit = v->indexAt(viewportPos);
  if (hit.isValid() && !v->selectionModel()->isSelected(hit)) {
    v->setCurrentIndex(hit);
  }

  // Menu and submenu: rounded corners (no system frame, translucent window background), theme colors.
  const auto styleMenu = [](QMenu &m) {
    m.setWindowFlags(m.windowFlags() | Qt::FramelessWindowHint | Qt::NoDropShadowWindowHint);
    m.setAttribute(Qt::WA_TranslucentBackground);
    m.setStyleSheet((QStringLiteral("QMenu{background:%1;border:1px solid %2;border-radius:10px;padding:5px;}"
                                   "QMenu::item{padding:6px 22px 6px 12px;border-radius:6px;color:%3;}"
                                   "QMenu::item:selected{background:%2;}"
                                   "QMenu::item:disabled{color:%4;}"
                                   "QMenu::separator{height:1px;background:%2;margin:5px 8px;}")
                        .arg(surface.name(), elevated.name(), text.name(), textDim.name())) + mango::theme::themeQss); // the [qss] of the theme goes last
  };
  QMenu menu(this);
  styleMenu(menu);

  const QMimeData *md = QGuiApplication::clipboard()->mimeData();
  const bool canPaste = md != nullptr && md->hasUrls();

  const auto add = [this](QMenu &m, const QString &lbl, const QString &key, bool enabled, auto fn) {
    QString caption = lbl;
    if (!key.isEmpty()) {
      caption += QLatin1Char('\t'); // Qt draws everything after the tab as a key hint on the right
      caption += key;
    }
    QAction *a = m.addAction(caption);
    a->setEnabled(enabled);
    connect(a, &QAction::triggered, this, fn);
  };

  const auto copyPaths = [this](const QStringList &paths) {
    QGuiApplication::clipboard()->setText(paths.join(QLatin1Char('\n')));
    emit message(paths.size() == 1 ? tr("Path copied") : tr("Paths copied: %1").arg(paths.size()));
  };

  if (hit.isValid()) {
    const QModelIndex nameIdx = hit.siblingAtColumn(0);
    const QString target = pathAt(nameIdx);
    const bool isDir = isDirAt(nameIdx);
    const QStringList sel = selectedPaths();
    const bool multi = sel.size() > 1;

    add(menu, tr("Open"), tr("Enter"), true, [this, target, isDir] { activatePath(target, isDir); });
    if (inTrash()) {
      add(menu, tr("Restore"), QString(), true, [this] { emit restoreRequested(); });
    }

    // Open with: the applications registered for the type of the clicked item (the default one first).
    QMenu *ow = menu.addMenu(tr("Open with"));
    styleMenu(*ow);
    const QString mime = isDir ? QStringLiteral("inode/directory") : QMimeDatabase().mimeTypeForFile(target).name();
    const QList<mango::apps::App> apps = mango::apps::appsForMime(mime);
    int shown = 0;
    for (const mango::apps::App &app : apps) {
      if (++shown > 12) {
        break;
      }
      const QIcon icon = app.icon.startsWith(QLatin1Char('/')) ? QIcon(app.icon) : QIcon::fromTheme(app.icon);
      QAction *a = ow->addAction(icon, app.name);
      connect(a, &QAction::triggered, this, [this, app, sel, mime] {
        const bool noDefault = mango::apps::defaultFor(mime).id.isEmpty();
        if (mango::apps::launch(app, sel) && noDefault && mango::apps::setDefault(mime, app.id)) {
          emit message(tr("%1 is now the default for this type").arg(app.name));
        }
      });
    }
    if (!apps.isEmpty()) {
      ow->addSeparator();
    }
    add(*ow, tr("Other application…"), QString(), true, [this, sel] { chooseApplication(sel); });

    if (isDir && !multi) {
      add(menu, tr("Open in new tab"), QString(), true, [this, target] { emit openInNewTabRequested(target); });
      add(menu, tr("Open in other pane"), QString(), true, [this, target] { emit openInOtherPaneRequested(target); });
      add(menu, tr("Open in new window"), QString(), true, [target] {
        QProcess::startDetached(QCoreApplication::applicationFilePath(), {QStringLiteral("--new-instance"), target});
      });
      add(menu, tr("Open in terminal"), QString(), true, [this, target] { emit openTerminalRequested(target); });
    }
    menu.addSeparator();
    add(menu, tr("Cut"), QStringLiteral("Ctrl+X"), true, [this] { emit cutRequested(); });
    add(menu, tr("Copy"), QStringLiteral("Ctrl+C"), true, [this] { emit copyRequested(); });
    add(menu, tr("Paste"), QStringLiteral("Ctrl+V"), canPaste, [this] { emit pasteRequested(); });
    add(menu, tr("Copy to…"), QString(), true, [this] { transferTo(false); });
    add(menu, tr("Move to…"), QString(), true, [this] { transferTo(true); });
        // Archives: extract when everything selected is an archive, compress always.
    // Tags: a check box for every known tag; it is on when all the selected items have the tag.
    QMenu *tm = menu.addMenu(tr("Tags"));
    styleMenu(*tm);
    {
      QList<QStringList> have;
      QStringList names = mango::tags::known();
      for (const QString &path : sel) {
        have << mango::tags::readNow(path);
        for (const QString &t : std::as_const(have.last())) {
          if (!names.contains(t, Qt::CaseInsensitive)) {
            names << t;
          }
        }
      }
      const auto applyTag = [this, sel](const QString &t, bool on) {
        int failed = 0;
        for (const QString &path : sel) {
          QStringList cur = mango::tags::readNow(path);
          qsizetype at = -1;
          for (qsizetype k = 0; k < cur.size(); ++k) {
            if (cur[k].compare(t, Qt::CaseInsensitive) == 0) {
              at = k;
            }
          }
          if (on && at < 0) {
            cur << t;
          } else if (!on && at >= 0) {
            cur.removeAt(at);
          } else {
            continue;
          }
          if (!mango::tags::write(path, cur)) {
            ++failed;
          }
        }
        if (on) {
          mango::tags::addKnown(t);
        }
        if (failed > 0) {
          emit message(tr("Tags are not supported here, or the file cannot be changed"));
        }
        view()->viewport()->update();
      };
      for (const QString &t : std::as_const(names)) {
        bool all = !sel.isEmpty();
        for (const QStringList &h : std::as_const(have)) {
          all = all && h.contains(t, Qt::CaseInsensitive);
        }
        QPixmap dot(12, 12);
        dot.fill(Qt::transparent);
        {
          QPainter pp(&dot);
          pp.setRenderHint(QPainter::Antialiasing);
          pp.setPen(Qt::NoPen);
          pp.setBrush(mango::tags::color(t));
          pp.drawEllipse(1, 1, 10, 10);
        }
        QAction *a = tm->addAction(QIcon(dot), t);
        a->setCheckable(true);
        a->setChecked(all);
        connect(a, &QAction::triggered, this, [applyTag, t, all] { applyTag(t, !all); });
      }
      tm->addSeparator();
      QAction *created = tm->addAction(tr("New tag…"));
      connect(created, &QAction::triggered, this, [this, applyTag] {
        QWidget *host = window();
        delete host->findChild<TagPanel *>(QString(), Qt::FindDirectChildrenOnly); // one card at a time
        auto *panel = new TagPanel(host, QString(), QColor());
        connect(panel, &TagPanel::accepted, this, [this, applyTag](const QString &name, const QColor &c) {
          mango::tags::setColor(name, c);
          mango::tags::addKnown(name);
          applyTag(name, true);
          emit tagsChanged();
        });
        connect(panel, &TagPanel::closed, this, &FileSystemPane::focusView);
      });
      QAction *clear = tm->addAction(tr("Clear tags"));
      connect(clear, &QAction::triggered, this, [this, sel] {
        for (const QString &path : sel) {
          mango::tags::write(path, {});
        }
        view()->viewport()->update();
      });
    }
    QMenu *am = menu.addMenu(tr("Archive"));
    styleMenu(*am);
    bool allArchives = true;
    for (const QString &p : sel) {
      allArchives = allArchives && mango::archive::isArchive(p);
    }
    if (allArchives) {
      const QString stem = mango::archive::baseName(QFileInfo(target).fileName());
      int archivers = 0;
      for (const mango::apps::App &app : apps) { // e.g. PeaZip, Ark, File Roller
        if (app.archiver && ++archivers <= 3) {
          add(*am, tr("Open in %1").arg(app.name), QString(), true, [app, sel] { mango::apps::launch(app, sel); });
        }
      }
      add(*am, multi ? tr("Extract each to its own folder") : tr("Extract to \"%1/\"").arg(stem), QString(), true,
          [this, sel] { emit archiveAction(QStringLiteral("extract-folder"), sel, QString()); });
      add(*am, tr("Extract here"), QString(), true,
          [this, sel] { emit archiveAction(QStringLiteral("extract-here"), sel, QString()); });
      add(*am, tr("Extract to…"), QString(), true, [this, sel] { extractTo(sel); });
      am->addSeparator();
    }
    for (const QString &fmt : {QStringLiteral("zip"), QStringLiteral("7z"), QStringLiteral("tar.xz")}) {
      const mango::archive::Format *f = mango::archive::formatById(fmt);
      add(*am, tr("Compress to %1").arg(f != nullptr ? f->label : fmt), QString(), f != nullptr,
          [this, sel, fmt] { emit archiveAction(QStringLiteral("compress"), sel, fmt); });
    }
    add(*am, tr("Compress…"), QString(), true,
        [this, sel] { emit archiveAction(QStringLiteral("compress"), sel, QString()); });
    if (convertImagesHook) { // pictures among the selected items: convert them (the card asks for the format)
      const QStringList imgs = mango::imageconv::images(sel);
      if (!imgs.isEmpty() && !mango::imageconv::formats().isEmpty()) {
        add(menu, imgs.size() == 1 ? tr("Convert image…") : tr("Convert %1 images…").arg(imgs.size()), QString(), true,
            [imgs] { convertImagesHook(imgs); });
      }
    }
    menu.addSeparator();
    add(menu, tr("Rename"), QStringLiteral("F2"), !multi, [this] { renameCurrent(); });
    add(menu, tr("Copy path"), QString(), true, [copyPaths, sel] { copyPaths(sel); });
    menu.addSeparator();
    if (!inTrash()) { // inside the trash "Delete" means "delete permanently"
      add(menu, tr("Move to trash"), QStringLiteral("Del"), true, [this] { emit deleteRequested(false); });
    }
    add(menu, tr("Delete permanently"), QStringLiteral("Shift+Del"), true, [this] { emit deleteRequested(true); });
    menu.addSeparator();
    add(menu, tr("Properties"), QStringLiteral("Ctrl+I"), true, [this, sel] { showProperties(sel); });

    // Commands of the current folder (for when the list leaves nowhere to click outside the items).
    QMenu *sub = menu.addMenu(tr("This folder"));
    styleMenu(*sub);
    add(*sub, tr("New folder"), QStringLiteral("Ctrl+Shift+N"), true, [this] { newFolder(); });
    add(*sub, tr("New file"), QStringLiteral("Ctrl+N"), true, [this] { newFile(); });
    add(*sub, tr("Select all"), QStringLiteral("Ctrl+A"), true, [this] { selectAllItems(); });
    sub->addSeparator();
    add(*sub, tr("Search in this folder"), QStringLiteral("/"), true, [this] { startSearch(); });
    add(*sub, tr("Open terminal here"), QStringLiteral("F4"), true, [this] { emit openTerminalRequested(path_); });
    add(*sub, tr("Paste as symlinks"), QString(), canPaste, [this] { emit pasteLinksRequested(); });
    add(*sub, tr("Bookmark"), keymap::hint(QStringLiteral("bookmark")), true,
        [this] { emit bookmarkRequested(); });
    add(*sub, tr("Copy folder path"), QString(), true, [copyPaths, p = path_] { copyPaths(QStringList{p}); });
    add(*sub, tr("Folder properties"), QString(), true, [this, p = path_] { showProperties(QStringList{p}); });
  } else {
    add(menu, tr("New folder"), QStringLiteral("Ctrl+Shift+N"), true, [this] { newFolder(); });
    add(menu, tr("New file"), QStringLiteral("Ctrl+N"), true, [this] { newFile(); });
    menu.addSeparator();
    add(menu, tr("Paste"), QStringLiteral("Ctrl+V"), canPaste, [this] { emit pasteRequested(); });
    add(menu, tr("Paste as symlinks"), QString(), canPaste, [this] { emit pasteLinksRequested(); });
    menu.addSeparator();
    add(menu, tr("Select all"), QStringLiteral("Ctrl+A"), true, [this] { selectAllItems(); });
    add(menu, tr("Search in this folder"), QStringLiteral("/"), true, [this] { startSearch(); });
    menu.addSeparator();
    add(menu, tr("Open terminal here"), QStringLiteral("F4"), true, [this] { emit openTerminalRequested(path_); });
    add(menu, tr("Open in new window"), QString(), true, [p = path_] {
      QProcess::startDetached(QCoreApplication::applicationFilePath(), {QStringLiteral("--new-instance"), p});
    });
    menu.addSeparator();
    add(menu, tr("Bookmark"), keymap::hint(QStringLiteral("bookmark")), true,
        [this] { emit bookmarkRequested(); });
    add(menu, tr("Open in new tab"), keymap::hint(QStringLiteral("newTab")), true,
        [this] { emit openInNewTabRequested(path_); });
    add(menu, tr("Copy folder path"), QString(), true, [copyPaths, p = path_] { copyPaths(QStringList{p}); });
    add(menu, tr("Properties"), QString(), true, [this, p = path_] { showProperties(QStringList{p}); });
  }
  if (menuExtender) { // plugins: items for the selected files or for the empty space of the folder
    const bool onItem = view()->indexAt(viewportPos).isValid();
    menuExtender(menu, onItem ? selectedPaths() : QStringList(), path_);
  }
  VimMenuKeys vimKeys;
  if (vimMenuKeys_) {
    QCoreApplication::instance()->installEventFilter(&vimKeys);
    QTimer::singleShot(0, &menu, [&menu] { // the first item is lit at once
      QKeyEvent down(QEvent::KeyPress, Qt::Key_Down, Qt::NoModifier);
      QCoreApplication::sendEvent(&menu, &down);
    });
  }
  vimMenuKeys_ = false;
  menu.exec(globalPos);
  QCoreApplication::instance()->removeEventFilter(&vimKeys);
}

bool FileSystemPane::eventFilter(QObject *o, QEvent *e) {
  if (e->type() == QEvent::FocusIn) {
    emit activated(this);
  }
  // Ctrl + wheel: the icon size goes one step up or down (small / medium / large, the setting of the Settings card).
  if (e->type() == QEvent::Wheel && (o == tree_->viewport() || o == grid_->viewport())) {
    auto *we = static_cast<QWheelEvent *>(e);
    if (we->modifiers() & Qt::ControlModifier) {
      wheelZoom_ += we->angleDelta().y(); // a touchpad sends small deltas: they add up to a step
      const int steps = wheelZoom_ / 120;
      if (steps != 0) {
        wheelZoom_ -= steps * 120;
        static const QStringList sizes = {QStringLiteral("small"), QStringLiteral("medium"), QStringLiteral("large")};
        const int now = std::max<int>(0, sizes.indexOf(Settings::instance().text(QStringLiteral("view/iconSize"))));
        const int next = std::clamp(now + steps, 0, static_cast<int>(sizes.size()) - 1);
        if (next != now) {
          Settings::instance().set(QStringLiteral("view/iconSize"), sizes.at(next));
        }
      }
      we->accept();
      return true;
    }
  }
  if (e->type() == QEvent::ContextMenu && (o == tree_->viewport() || o == grid_->viewport())) {
    auto *ce = static_cast<QContextMenuEvent *>(e);
    QPoint vp = ce->pos();
    QPoint global = ce->globalPos();
    if (ce->reason() == QContextMenuEvent::Keyboard) { // the Menu key: show the menu at the current item
      const QModelIndex c = view()->currentIndex();
      if (c.isValid()) {
        vp = view()->visualRect(c).center();
        global = view()->viewport()->mapToGlobal(vp);
      }
    }
    showContextMenu(vp, global);
    return true;
  }
  if (o == tree_->viewport() && handleBandEvent(e)) {
    return true;
  }
  if (e->type() != QEvent::KeyPress) {
    return QFrame::eventFilter(o, e);
  }
  auto *ke = static_cast<QKeyEvent *>(e);

  // The search field: the arrows move through the results while the focus stays in the field.
  if (o == filter_) {
    switch (ke->key()) {
    case Qt::Key_Escape:
      closeSearch(true);
      return true;
    case Qt::Key_Return:
    case Qt::Key_Enter:
      if (searchActive_) {
        openResult(results_->currentIndex(), (ke->modifiers() & Qt::ControlModifier) != 0);
      } else {
        focusView();
      }
      return true;
    case Qt::Key_Up:
    case Qt::Key_Down:
    case Qt::Key_PageUp:
    case Qt::Key_PageDown:
      if (searchActive_) {
        QCoreApplication::sendEvent(results_, ke);
        return true;
      }
      return false;
    default:
      return false;
    }
  }
  // The results list: typing continues in the search field.
  if (o == results_) {
    if (ke->key() == Qt::Key_Escape) {
      closeSearch(true);
      return true;
    }
    if ((ke->key() == Qt::Key_Return || ke->key() == Qt::Key_Enter) && (ke->modifiers() & Qt::ControlModifier)) {
      openResult(results_->currentIndex(), true);
      return true;
    }
    const bool typing = !ke->text().isEmpty() && ke->text().at(0).isPrint() &&
                        !(ke->modifiers() & (Qt::ControlModifier | Qt::AltModifier));
    if (typing || ke->key() == Qt::Key_Backspace) {
      filter_->setFocus();
      QCoreApplication::sendEvent(filter_, ke);
      return true;
    }
    return false;
  }

  // Keys of the file list itself.
  const Qt::KeyboardModifiers mods = ke->modifiers();
  const int key = latinKey(ke);
  if (vimMode_) { // the indicator is refreshed after the key has been handled
    QTimer::singleShot(0, this, &FileSystemPane::vimStatus);
  }
  // To the first or the last row; the view scrolls to it.
  const auto jump = [this](bool end) {
    QAbstractItemView *v = view();
    const QModelIndex root = v->rootIndex();
    const int rows = proxy_->rowCount(root);
    if (rows == 0) {
      return;
    }
    const QModelIndex idx = proxy_->index(end ? rows - 1 : 0, 0, root);
    v->setCurrentIndex(idx);
    v->scrollTo(idx);
  };
  const auto gotoRow = [this](int row) { // a row by number, counted from 0
    QAbstractItemView *v = view();
    const QModelIndex root = v->rootIndex();
    const int rows = proxy_->rowCount(root);
    if (rows == 0) {
      return;
    }
    const QModelIndex idx = proxy_->index(std::clamp(row, 0, rows - 1), 0, root);
    v->setCurrentIndex(idx);
    v->scrollTo(idx);
  };
  if (mods == Qt::ControlModifier) {
    switch (key) {
    case Qt::Key_C:
      emit copyRequested();
      return true;
    case Qt::Key_X:
      emit cutRequested();
      return true;
    case Qt::Key_V:
      emit pasteRequested();
      return true;
    case Qt::Key_L:
      startAddressEdit();
      return true;
    case Qt::Key_N:
      newFile();
      return true;
    case Qt::Key_A:
      selectAllItems();
      return true;
    case Qt::Key_F:
      startSearch();
      return true;
      case Qt::Key_I:
        showProperties();
        return true;
      default:
      return false;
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
  if (vimMode_ && mods == Qt::ShiftModifier && key == Qt::Key_G) { // G, or 12G
    const int c = vimCount_;
    vimCount_ = 0;
    vimPending_ = QChar();
    if (c > 0) {
      gotoRow(c - 1);
    } else {
      jump(true);
    }
    return true;
  }
  if (vimMode_ && mods == Qt::ShiftModifier && key == Qt::Key_D) { // D: the selected items to the trash, like Del
    vimCount_ = 0;
    vimPending_ = QChar();
    emit deleteRequested(false);
    return true;
  }
  if (mods == (Qt::ControlModifier | Qt::ShiftModifier) && key == Qt::Key_A) { // invert the selection
    const QModelIndex root = view()->rootIndex();
    const int rows = proxy_->rowCount(root);
    if (rows > 0) {
      view()->selectionModel()->select(
          QItemSelection(proxy_->index(0, 0, root), proxy_->index(rows - 1, proxy_->columnCount(root) - 1, root)),
          QItemSelectionModel::Toggle);
      markMode_ = true;
      visualMode_ = false;
    }
    return true;
  }
  if (mods != Qt::NoModifier) {
    return false;
  }
  // Without the vim mode the letters are left to the view: it jumps to the item that starts with the typed text.
  const bool vimKey = key == Qt::Key_J || key == Qt::Key_K || key == Qt::Key_H || key == Qt::Key_L ||
                      key == Qt::Key_G || key == Qt::Key_V || key == Qt::Key_Space || key == Qt::Key_Y ||
                      key == Qt::Key_D || key == Qt::Key_P || key == Qt::Key_R ||
                      (key >= Qt::Key_0 && key <= Qt::Key_9);
  if (vimKey && !vimMode_) {
    return false;
  }

    if (vimMode_) {
    // Digits build a count; a lone 0 is not a count.
    if (key >= Qt::Key_0 && key <= Qt::Key_9 && (key != Qt::Key_0 || vimCount_ > 0)) {
      vimCount_ = std::min(vimCount_ * 10 + (key - Qt::Key_0), 9999);
      return true;
    }
    const int count = vimCount_;
    const int n = std::max(1, count);
    const QChar pend = vimPending_;
    vimCount_ = 0;
    vimPending_ = QChar();
    if (key == Qt::Key_Escape && (count > 0 || !pend.isNull())) {
      return true; // the first Esc only cancels the unfinished command
    }
    // yy / dd: the marked items; without marks, n rows starting from the current one
    const auto yankOrCut = [this, n](bool cut) {
      QItemSelectionModel *sm = view()->selectionModel();
      const QModelIndex cur = view()->currentIndex();
      const bool marked = markMode_ || visualMode_ || sm->selectedRows().size() > 1;
      if (!marked && cur.isValid() && n > 1) {
        const QModelIndex root = view()->rootIndex();
        const int last = std::min(cur.row() + n, proxy_->rowCount(root)) - 1;
        sm->select(QItemSelection(proxy_->index(cur.row(), 0, root),
                                  proxy_->index(last, proxy_->columnCount(root) - 1, root)),
                   QItemSelectionModel::ClearAndSelect);
        if (cut) {
          emit cutRequested();
        } else {
          emit copyRequested();
        }
        sm->clearSelection();
        sm->select(cur, QItemSelectionModel::Select | QItemSelectionModel::Rows);
        return;
      }
      if (cut) {
        emit cutRequested();
      } else {
        emit copyRequested();
      }
    };
    if (pend == QLatin1Char('g') && key == Qt::Key_G) {
      gotoRow(count > 0 ? count - 1 : 0);
      return true;
    }
    if (pend == QLatin1Char('y') && key == Qt::Key_Y) {
      yankOrCut(false);
      return true;
    }
    if (pend == QLatin1Char('d') && key == Qt::Key_D) {
      yankOrCut(true);
      return true;
    }
    // any other key drops the unfinished command and works on its own
    switch (key) {
    case Qt::Key_H:
    case Qt::Key_L:
      if (!gridMode_) {
        break; // the list: parent folder / open
      }
      for (int i = 0; i < n; ++i) {
        stepCursor(key == Qt::Key_L ? Qt::Key_Right : Qt::Key_Left);
      }
      return true;
    case Qt::Key_J:
    case Qt::Key_K:
      for (int i = 0; i < n; ++i) {
        stepCursor(key == Qt::Key_J ? Qt::Key_Down : Qt::Key_Up);
      }
      return true;
    case Qt::Key_G:
    case Qt::Key_Y:
    case Qt::Key_D:
      vimPending_ = key == Qt::Key_G ? QLatin1Char('g') : key == Qt::Key_Y ? QLatin1Char('y') : QLatin1Char('d');
      vimCount_ = count;
      return true;
    case Qt::Key_P:
      emit pasteRequested();
      return true;
    case Qt::Key_X:
      executeSelected();
      return true;
    case Qt::Key_R: // rename the current item, like F2
      renameCurrent();
      return true;
    case Qt::Key_C: { // the context menu of the current item; h j k l move in it
      const QModelIndex cur = view()->currentIndex();
      if (!cur.isValid()) {
        return true;
      }
      const QPoint vp = view()->visualRect(cur).center();
      vimMenuKeys_ = true;
      showContextMenu(vp, view()->viewport()->mapToGlobal(vp));
      return true;
    }
    default:
      break;
    }
  }

  switch (key) {
  case Qt::Key_Q: // vim: q closes the program
    if (!vimMode_) return false;
    window()->close();
    return true;
  case Qt::Key_Slash:
    startSearch();
    return true;
  case Qt::Key_Delete:
    emit deleteRequested(false);
    return true;
  case Qt::Key_F2:
    renameCurrent();
    return true;
  case Qt::Key_F4:
    emit openTerminalRequested(path_);
    return true;
  case Qt::Key_J: // Vim-style navigation
    stepCursor(Qt::Key_Down);
    return true;
    case Qt::Key_G: { // gg: the first item (the second g within 600 ms)
      static QElapsedTimer lastG;
      if (lastG.isValid() && lastG.elapsed() < 600) {
        lastG.invalidate();
        jump(false);
      } else {
        lastG.start();
      }
      return true;
    }
  case Qt::Key_K:
    stepCursor(Qt::Key_Up);
    return true;
  case Qt::Key_H:
  case Qt::Key_Backspace:
    goUp();
    return true;
    case Qt::Key_Left:
    case Qt::Key_Right:
      if (!gridMode_) {
        return false;
      }
      [[fallthrough]];
    case Qt::Key_Down:
    case Qt::Key_Up:
      // a key sent by stepCursor() itself is not spontaneous: it goes to the view as is
      if ((!markMode_ && !visualMode_) || !ke->spontaneous()) {
        return false; // the usual arrows
      }
      stepCursor(key);
      return true;
    case Qt::Key_Space: { // mark the item and go down
      const QModelIndex cur = view()->currentIndex();
      if (!cur.isValid()) {
        return true;
      }
      QItemSelectionModel *sm = view()->selectionModel();
      // the first press marks the current item alone; the next ones toggle
      const bool marking = markMode_ || sm->selectedRows().size() > 1;
      markMode_ = true;
      visualMode_ = false;
      sm->select(cur, marking ? QItemSelectionModel::Toggle | QItemSelectionModel::Rows
                              : QItemSelectionModel::ClearAndSelect | QItemSelectionModel::Rows);
      stepCursor(Qt::Key_Down);
      return true;
    }
    case Qt::Key_V: { // visual mode: the range from here
      if (visualMode_) {
        visualMode_ = false;
        emit message(tr("Selection kept"));
        return true;
      }
      const QModelIndex cur = view()->currentIndex();
      if (cur.isValid()) {
        visualMode_ = true;
        markMode_ = false;
        visualAnchor_ = QPersistentModelIndex(cur.siblingAtColumn(0));
        view()->selectionModel()->select(cur, QItemSelectionModel::ClearAndSelect | QItemSelectionModel::Rows);
        emit message(tr("Visual selection: j / k, Esc to cancel"));
      }
      return true;
    }
    case Qt::Key_Escape: {
      QItemSelectionModel *sm = view()->selectionModel();
      if (!markMode_ && !visualMode_ && sm->selectedRows().size() <= 1) {
        return false;
      }
      markMode_ = false;
      visualMode_ = false;
      const QModelIndex cur = view()->currentIndex();
      sm->clearSelection();
      if (cur.isValid()) {
        sm->select(cur, QItemSelectionModel::Select | QItemSelectionModel::Rows);
      }
      return true;
    }
  case Qt::Key_L: {
    const auto i = view()->currentIndex();
    if (i.isValid()) {
      openIndex(i);
    }
    return true;
  }
  default:
    break;
  }
  return false;
}

  // ---------- An archive as a folder ----------

bool FileSystemPane::inArchive() const { return archive_ != nullptr && archive_->active(); }

void FileSystemPane::openArchive(const QString &archive, const QString &inner) {
  closeSearch(false);
  if (inArchive() && archive_->archive() == archive && archive_->ready()) { // the same archive: just move inside
    archive_->enter(inner);
    return;
  }
  trashBar_->hide();
  archive_->open(archive, inner);
  path_ = archive_->virtualPath();
  crumbs_->setPath(path_);
  stack_->setCurrentIndex(3);
  emit pathChanged(path_);
  emit archiveAction(QStringLiteral("list"), QStringList{archive}, QString::number(reinterpret_cast<quintptr>(this)));
  QTimer::singleShot(0, this, [this] {
    if (inArchive()) {
      archive_->view()->setFocus();
    }
  });
}

void FileSystemPane::leaveArchive() {
  archive_->clear();
  stack_->setCurrentIndex(gridMode_ ? 1 : 0);
}

void FileSystemPane::setArchiveEntries(const QString &archive, const QList<mango::archive::Entry> &entries,
                                       const QString &error) {
  if (inArchive() && archive_->archive() == archive) {
    archive_->setEntries(entries, error);
  }
}

void FileSystemPane::showArchiveMenu(const QPoint &global) {
  using namespace mango::theme;
  QMenu menu(this);
  menu.setWindowFlags(menu.windowFlags() | Qt::FramelessWindowHint | Qt::NoDropShadowWindowHint);
  menu.setAttribute(Qt::WA_TranslucentBackground);
  menu.setStyleSheet((QStringLiteral("QMenu{background:%1;border:1px solid %2;border-radius:10px;padding:5px;}"
                                    "QMenu::item{padding:6px 22px 6px 12px;border-radius:6px;color:%3;}"
                                    "QMenu::item:selected{background:%2;}"
                                    "QMenu::item:disabled{color:%4;}"
                                    "QMenu::separator{height:1px;background:%2;margin:5px 8px;}")
                         .arg(surface.name(), elevated.name(), text.name(), textDim.name())) + mango::theme::themeQss); // the [qss] of the theme goes last
  const QString archive = archive_->archive();
  const QStringList sel = archive_->selectedInner();
  const QString here = QFileInfo(archive).absolutePath();
  const QString stem = mango::archive::baseName(QFileInfo(archive).fileName());
  if (!sel.isEmpty()) {
    if (sel.size() == 1 && !archive_->selectedIsDir()) {
      menu.addAction(tr("Open"), this, [this, archive, sel] {
        emit archiveAction(QStringLiteral("open-entry"), QStringList{archive}, sel.first());
      });
    }
    menu.addAction(tr("Extract selected to…"), this, [this, archive, sel, here] {
      const QString dest = pickFolder(this, tr("Extract to…"), here);
      if (!dest.isEmpty()) {
        emit archiveAction(QStringLiteral("extract-entries"), QStringList{archive, QDir::cleanPath(dest)} + sel,
                           QString());
      }
    });
    menu.addAction(tr("Extract selected here"), this, [this, archive, sel, here] {
      emit archiveAction(QStringLiteral("extract-entries"), QStringList{archive, here} + sel, QString());
    });
    menu.addSeparator();
  }
  menu.addAction(tr("Extract all to \"%1/\"").arg(stem), this, [this, archive] {
    emit archiveAction(QStringLiteral("extract-folder"), QStringList{archive}, QString());
  });
  menu.addAction(tr("Extract all to…"), this, [this, archive] { extractTo(QStringList{archive}); });
  const QList<mango::apps::App> apps = mango::apps::appsForMime(QMimeDatabase().mimeTypeForFile(archive).name());
  int shown = 0;
  for (const mango::apps::App &app : apps) { // e.g. PeaZip, Ark, File Roller
    if (app.archiver && ++shown <= 3) {
      if (shown == 1) {
        menu.addSeparator();
      }
      menu.addAction(tr("Open in %1").arg(app.name), this, [app, archive] {
        mango::apps::launch(app, QStringList{archive});
      });
    }
  }
  menu.exec(global);
}

// ---------- The trash ----------

bool FileSystemPane::inTrash() const { return mango::fileops::isTrashRoot(path_); }

void FileSystemPane::updateTrashBar() {
  if (trashBar_ == nullptr || !inTrash()) {
    return;
  }
  const bool selected = view()->selectionModel()->hasSelection(); // a real selection, not just the current row
  const bool notEmpty = proxy_->rowCount(view()->rootIndex()) > 0;
  restoreBtn_->setEnabled(selected);
  deleteBtn_->setText(selected ? tr("Delete permanently") : tr("Empty trash"));
  deleteBtn_->setEnabled(selected || notEmpty);
}

// ---------- A sort order for every folder ----------

namespace {
QString folderSortKey(const QString &folder) {
  return QStringLiteral("folderSort/") + QString::fromLatin1(QUrl::toPercentEncoding(folder));
}
} // namespace

// The user clicked a column header: the choice belongs to this folder only. The default (name, ascending)
// is not stored.
void FileSystemPane::rememberFolderSort(int column, Qt::SortOrder order) {
  if (path_.isEmpty() || inArchive() || searchActive_) {
    return;
  }
  QSettings s;
  if (column == 0 && order == Qt::AscendingOrder) {
    s.remove(folderSortKey(path_));
  } else {
    s.setValue(folderSortKey(path_), column * 2 + (order == Qt::DescendingOrder ? 1 : 0));
  }
}

// Every folder has its own sort order; a folder without a saved one is sorted by name.
void FileSystemPane::applyFolderSort() {
  int column = 0;
  Qt::SortOrder order = Qt::AscendingOrder;
  const QVariant v = QSettings().value(folderSortKey(path_));
  if (v.isValid()) {
    bool ok = false;
    const int code = v.toInt(&ok);
    const int col = code / 2;
    if (ok && code >= 0 && col <= 3 && col != 2) { // column 2 (type) is hidden
      column = col;
      order = (code % 2) != 0 ? Qt::DescendingOrder : Qt::AscendingOrder;
    }
  }
  QHeaderView *h = tree_->header();
  if (h->sortIndicatorSection() == column && h->sortIndicatorOrder() == order) {
    return; // already sorted this way: no pointless re-sort of a big folder
  }
  applyingSort_ = true;
  tree_->sortByColumn(column, order);
  applyingSort_ = false;
}


// ---------- Picker mode (a file chooser dialog) ----------

void FileSystemPane::setPickerMode(bool on) { pickerMode_ = on; }

void FileSystemPane::setNameFilters(const QStringList &globs) {
  model_->setNameFilters(globs);
  model_->setNameFilterDisables(false); // hide what does not match instead of dimming it
}

QStringList FileSystemPane::pickedPaths() const {
  QStringList out;
  if (inArchive()) {
    return out;
  }
  const QModelIndexList sel = view()->selectionModel()->selectedIndexes();
  for (const QModelIndex &i : sel) {
    if (i.column() == 0) { // the list shows one row per item; the grid has column 0 only
      const QString p = pathAt(i);
      if (!p.isEmpty()) {
        out << p;
      }
    }
  }
  return out;
}

// ---------- Zen mode: the address bar ----------

void FileSystemPane::setAddressHidden(bool hidden) {
  if (addressHidden_ == hidden) {
    return;
  }
  addressHidden_ = hidden;
  crumbs_->setVisible(!hidden);
  branch_->setVisible(!hidden);
}

void FileSystemPane::peekAddress(bool show) {
  if (addressHidden_) {
    crumbs_->setVisible(show);
    branch_->setVisible(show);
  }
}

bool FileSystemPane::addressEditing() const { return crumbs_->editing(); }

void FileSystemPane::startAddressEdit() {
  if (addressReveal_ < 1.0) {
    setAddressReveal(1.0); // the path bar is out of the way (zen mode): it comes back at once
  }
  crumbs_->startEdit();
}

int FileSystemPane::contentTop() const { return stack_->mapTo(this, QPoint(0, 0)).y(); }

void FileSystemPane::setAddressReveal(double t) {
  t = std::clamp(t, 0.0, 1.0);
  if (qFuzzyCompare(addressReveal_ + 1.0, t + 1.0)) {
    return;
  }
  addressReveal_ = t;
  if (addressFloating_) {
    placeAddress();
    return;
  }
  const int full = mango::theme::metrics::rowHeight + 4; // the same height as BreadcrumbBar has
  crumbs_->setFixedHeight(qRound(full * t));
  crumbs_->setVisible(t > 0.0);
  branch_->setVisible(t > 0.0);
}

// Zen mode: the row of the path bar leaves the layout of the pane, so the list does not move or resize
// when the bar comes and goes. The bar floats over the list in a card.
void FileSystemPane::setAddressFloating(bool on) {
  if (addressFloating_ == on) {
    return;
  }
  auto *l = qobject_cast<QVBoxLayout *>(layout());
  if (l == nullptr) {
    return;
  }
  if (on) {
    for (int i = 0; i < l->count() && addressRow_ == nullptr; ++i) {
      QLayout *row = l->itemAt(i)->layout();
      if (row == nullptr) {
        continue;
      }
      for (int j = 0; j < row->count(); ++j) {
        if (row->itemAt(j)->widget() == crumbs_) {
          l->takeAt(i);
          addressRow_ = qobject_cast<QBoxLayout *>(row);
          break;
        }
      }
    }
    if (addressRow_ == nullptr) {
      return;
    }
    addressRow_->removeWidget(crumbs_);
    addressRow_->removeWidget(branch_);
    addressBox_ = new QFrame(this);
    addressBox_->setObjectName(QStringLiteral("Overlay"));
    auto *h = new QHBoxLayout(addressBox_);
    h->setContentsMargins(4, 2, 8, 2);
    h->setSpacing(6);
    h->addWidget(crumbs_, 1);
    h->addWidget(branch_);
    crumbs_->setFixedHeight(mango::theme::metrics::rowHeight + 4);
    crumbs_->show();
    branch_->show();
    addressFloating_ = true;
    addressBox_->setVisible(addressReveal_ > 0.0);
    placeAddress();
  } else {
    addressFloating_ = false;
    if (addressBox_ != nullptr) {
      crumbs_->setParent(this);
      branch_->setParent(this);
      delete addressBox_;
      addressBox_ = nullptr;
    }
    if (addressRow_ != nullptr) {
      addressRow_->insertWidget(0, crumbs_, 1);
      addressRow_->addWidget(branch_);
      l->insertLayout(0, addressRow_);
      addressRow_ = nullptr;
    }
    crumbs_->show();
    branch_->show();
    crumbs_->setFixedHeight(qRound((mango::theme::metrics::rowHeight + 4) * addressReveal_));
    crumbs_->setVisible(addressReveal_ > 0.0);
    branch_->setVisible(addressReveal_ > 0.0);
  }
}

// The card slides down from above the top edge of the pane.
void FileSystemPane::placeAddress() {
  if (!addressFloating_ || addressBox_ == nullptr) {
    return;
  }
  const int h = addressBox_->sizeHint().height();
  const int top = 4;
  const int y = qRound(top - (h + top) * (1.0 - addressReveal_));
  const QRect r(8, y, std::max(100, width() - 16), h);
  addressBox_->setVisible(addressReveal_ > 0.0);
  if (addressBox_->geometry() != r) {
    addressBox_->setGeometry(r);
  }
  addressBox_->raise();
}

int FileSystemPane::topInset() const {
  int top = stack_->mapTo(this, QPoint(0, 0)).y();
  if (addressFloating_ && addressBox_ != nullptr && addressBox_->isVisible()) {
    top = std::max(top, addressBox_->geometry().bottom() + 1);
  }
  return top;
}

void FileSystemPane::resizeEvent(QResizeEvent *e) {
  QFrame::resizeEvent(e);
  placeAddress();
}

// The destructor waits for the thread that computes folder sizes; in a big folder that takes seconds and the
// window would not answer. So the pane first goes out of sight and stops the work, and is deleted afterwards.
void FileSystemPane::releaseLater() {
  hide();
  ++scanGen_; // the size scan stops at its next check
  auto *timer = new QTimer(this);
  timer->setInterval(100);
  connect(timer, &QTimer::timeout, this, [this] {
    if (sizePool_.activeThreadCount() == 0) {
      deleteLater();
    }
  });
  timer->start();
}
