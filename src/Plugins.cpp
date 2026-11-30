#include "Plugins.hpp"
#include "CommandPalette.hpp"
#include <QDesktopServices>
#include <QDir>
#include <QEvent>
#include <QFile>
#include <QFileInfo>
#include <QImage>
#include <QImageReader>
#include <QPainter>
#include <QRegularExpression>
#include <QSet>
#include <QSettings>
#include <QStandardPaths>
#include <QTimer>
#include <QUrl>
#include <algorithm>
#include <cmath>

namespace mango::plugins {
namespace {
constexpr qint64 kMaxImageBytes = 16 * 1024 * 1024;
constexpr int kMaxImageSide = 8192;

// "[section]" and "key = value"; a comment is a line starting with # or ; or the tail after whitespace and #.
QHash<QString, QString> readIni(const QString &path) {
  QHash<QString, QString> kv;
  QFile f(path);
  if (!f.open(QIODevice::ReadOnly | QIODevice::Text)) {
    return kv;
  }
  static const QRegularExpression inlineComment(QStringLiteral("\\s+[#;].*$"));
  QString section;
  const QStringList lines = QString::fromUtf8(f.read(65536)).split(QLatin1Char('\n')); // a manifest is small
  for (QString raw : lines) {
    const QString line = raw.remove(QLatin1Char('\r')).trimmed();
    if (line.isEmpty() || line.startsWith(QLatin1Char('#')) || line.startsWith(QLatin1Char(';'))) {
      continue;
    }
    if (line.startsWith(QLatin1Char('[')) && line.endsWith(QLatin1Char(']'))) {
      section = line.mid(1, line.size() - 2).trimmed().toLower();
      continue;
    }
    const qsizetype eq = line.indexOf(QLatin1Char('='));
    if (eq <= 0) {
      continue;
    }
    QString val = line.mid(eq + 1).trimmed();
    val.remove(inlineComment);
    val = val.trimmed();
    if (val.size() >= 2 && val.startsWith(QLatin1Char('"')) && val.endsWith(QLatin1Char('"'))) {
      val = val.mid(1, val.size() - 2);
    }
    kv.insert(section + QLatin1Char('.') + line.left(eq).trimmed().toLower(), val);
  }
  return kv;
}
} // namespace

Manifest loadManifest(const QString &dir) {
  Manifest m;
  const QFileInfo di(dir);
  m.dir = di.canonicalFilePath();
  const QString folder = di.fileName();
  m.id = folder.toLower();
  m.name = folder;
  const auto fail = [&m](const QString &why) {
    m.error = why;
    return m;
  };

  const QHash<QString, QString> kv = readIni(m.dir + QStringLiteral("/plugin.ini"));
  if (kv.isEmpty()) {
    return fail(QStringLiteral("plugin.ini is missing or empty"));
  }
  static const QRegularExpression idRe(QStringLiteral("^[a-z0-9][a-z0-9._-]{0,63}$"));
  m.id = kv.value(QStringLiteral("plugin.id"), folder).toLower();
  if (!idRe.match(m.id).hasMatch()) {
    return fail(QStringLiteral("id may contain only a-z, 0-9, dot, dash and underscore"));
  }
  m.name = kv.value(QStringLiteral("plugin.name"), folder);
  m.version = kv.value(QStringLiteral("plugin.version"));
  m.author = kv.value(QStringLiteral("plugin.author"));
  m.description = kv.value(QStringLiteral("plugin.description"));
  m.type = kv.value(QStringLiteral("plugin.type")).toLower();
  if (m.type != QLatin1String("decoration")) {
    return fail(QStringLiteral("unsupported type \"%1\"").arg(m.type));
  }

  const auto num = [&kv](const QString &key, int lo, int hi, int &dst) -> QString {
    const QString k = QStringLiteral("decoration.") + key;
    if (!kv.contains(k)) {
      return {};
    }
    bool ok = false;
    const int v = kv.value(k).toInt(&ok);
    if (!ok || v < lo || v > hi) {
      return QStringLiteral("%1 must be a number from %2 to %3").arg(key).arg(lo).arg(hi);
    }
    dst = v;
    return {};
  };
  QString err = num(QStringLiteral("frames"), 1, 512, m.frames);
  if (err.isEmpty()) {
    err = num(QStringLiteral("columns"), 0, 512, m.columns);
  }
  if (err.isEmpty()) {
    err = num(QStringLiteral("fps"), 1, 30, m.fps);
  }
  if (err.isEmpty()) {
    err = num(QStringLiteral("size"), 16, 400, m.size);
  }
  if (err.isEmpty()) {
    err = num(QStringLiteral("margin"), 0, 200, m.margin);
  }
  if (!err.isEmpty()) {
    return fail(err);
  }
  if (m.columns > m.frames) {
    return fail(QStringLiteral("columns cannot be more than frames"));
  }
  const QString op = QStringLiteral("decoration.opacity");
  if (kv.contains(op)) {
    bool ok = false;
    const double v = kv.value(op).toDouble(&ok);
    if (!ok || v < 0.05 || v > 1.0) {
      return fail(QStringLiteral("opacity must be a number from 0.05 to 1"));
    }
    m.opacity = v;
  }
  const QString c = kv.value(QStringLiteral("decoration.corner"), QStringLiteral("bottom-right")).toLower();
  if (c == QLatin1String("top-left")) {
    m.corner = Corner::TopLeft;
  } else if (c == QLatin1String("top-right")) {
    m.corner = Corner::TopRight;
  } else if (c == QLatin1String("bottom-left")) {
    m.corner = Corner::BottomLeft;
  } else if (c == QLatin1String("bottom-right")) {
    m.corner = Corner::BottomRight;
  } else {
    return fail(QStringLiteral("corner must be top-left, top-right, bottom-left or bottom-right"));
  }

  // The picture stays inside the folder of the plugin: no absolute paths, no "..", no symlinks out of it.
  const QString img = kv.value(QStringLiteral("decoration.image"));
  if (img.isEmpty() || QDir::isAbsolutePath(img) || img.split(QLatin1Char('/')).contains(QStringLiteral(".."))) {
    return fail(QStringLiteral("image must be a relative path inside the plugin folder"));
  }
  const QFileInfo fi(m.dir + QLatin1Char('/') + img);
  const QString canon = fi.canonicalFilePath();
  if (canon.isEmpty() || !canon.startsWith(m.dir + QLatin1Char('/'))) {
    return fail(QStringLiteral("image not found or outside the plugin folder"));
  }
  const QString suffix = fi.suffix().toLower();
  if (suffix != QLatin1String("png") && suffix != QLatin1String("webp") && suffix != QLatin1String("jpg") &&
      suffix != QLatin1String("jpeg")) {
    return fail(QStringLiteral("image must be png, webp or jpg"));
  }
  if (fi.size() > kMaxImageBytes) {
    return fail(QStringLiteral("image is larger than 16 MB"));
  }
  const QSize sz = QImageReader(canon).size();
  if (!sz.isValid() || sz.width() > kMaxImageSide || sz.height() > kMaxImageSide) {
    return fail(QStringLiteral("image cannot be read or is larger than 8192 px"));
  }
  m.image = canon;
  return m;
}
} // namespace mango::plugins

using mango::plugins::Corner;
using mango::plugins::Manifest;

// ---------- DecorationOverlay ----------

DecorationOverlay::DecorationOverlay(const Manifest &m, QWidget *host, QWidget *anchor)
    : QWidget(host), m_(m), anchor_(anchor) {
  setAttribute(Qt::WA_TransparentForMouseEvents);
  setAttribute(Qt::WA_NoSystemBackground);
  setFocusPolicy(Qt::NoFocus);
  setStyleSheet(QStringLiteral("background:transparent;")); // the global QSS would paint a solid background
  const QPixmap src(m.image);
  columns_ = m.columns > 0 ? m.columns : m.frames;
  const int rows = (m.frames + columns_ - 1) / columns_;
  const QSize srcFrame(src.width() / columns_, src.height() / rows);
  if (src.isNull() || srcFrame.isEmpty()) {
    return; // valid_ stays false
  }
  const int h = m.size;
  const int w = std::max(1, static_cast<int>(std::lround(static_cast<double>(h) * srcFrame.width() / srcFrame.height())));
  frame_ = QSize(w, h);
  sheet_ = src.scaled(QSize(frame_.width() * columns_, frame_.height() * rows), Qt::IgnoreAspectRatio,
                      Qt::SmoothTransformation); // once, not on every frame
  setFixedSize(frame_);
  anchor_->installEventFilter(this);
  timer_ = new QTimer(this);
  timer_->setInterval(1000 / m.fps);
  connect(timer_, &QTimer::timeout, this, &DecorationOverlay::tick);
  timer_->start();
  valid_ = true;
  reposition();
}

bool DecorationOverlay::eventFilter(QObject *o, QEvent *e) {
  if (o == anchor_ && (e->type() == QEvent::Resize || e->type() == QEvent::Move || e->type() == QEvent::Show)) {
    reposition();
  }
  return QWidget::eventFilter(o, e);
}

void DecorationOverlay::reposition() {
  const QRect r = anchor_->geometry(); // the central area: above the status bar
  const bool right = m_.corner == Corner::TopRight || m_.corner == Corner::BottomRight;
  const bool bottom = m_.corner == Corner::BottomLeft || m_.corner == Corner::BottomRight;
  const int x = right ? r.right() - width() - m_.margin + 1 : r.left() + m_.margin;
  const int y = bottom ? r.bottom() - height() - m_.margin + 1 : r.top() + m_.margin;
  move(x, y);
}

void DecorationOverlay::tick() {
  if (window()->isMinimized()) {
    return;
  }
  index_ = (index_ + 1) % m_.frames;
  update();
}

void DecorationOverlay::paintEvent(QPaintEvent *) {
  QPainter p(this);
  p.setOpacity(m_.opacity);
  const QRect src((index_ % columns_) * frame_.width(), (index_ / columns_) * frame_.height(), frame_.width(),
                  frame_.height());
  p.drawPixmap(QPoint(0, 0), sheet_, src);
}

// ---------- PluginManager ----------

PluginManager::PluginManager(QWidget *host, QWidget *anchor, CommandPalette *palette)
    : QObject(host), host_(host), anchor_(anchor), palette_(palette) {
  ensureExample();
  palette_->registerCommand({QStringLiteral("plugins.reload"), tr("Plugins: reload"), tr("rescan the folder"),
                             [this] {
                               reload();
                               emit message(tr("Plugins reloaded"));
                             }});
  palette_->registerCommand({QStringLiteral("plugins.open"), tr("Plugins: open folder"), QString(),
                             [this] { QDesktopServices::openUrl(QUrl::fromLocalFile(dir())); }});
  reload();
}

QString PluginManager::dir() const {
  return QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation) + QStringLiteral("/ebony/plugins");
}

bool PluginManager::isEnabled(const QString &id) const {
  return QSettings().value(QStringLiteral("plugins/enabled")).toStringList().contains(id);
}

void PluginManager::setEnabled(const QString &id, bool on) {
  QSettings s;
  QStringList l = s.value(QStringLiteral("plugins/enabled")).toStringList();
  l.removeAll(id);
  if (on) {
    l << id;
  }
  s.setValue(QStringLiteral("plugins/enabled"), l);
  rebuildOverlays();
  QTimer::singleShot(0, this, &PluginManager::rebuildCommands); // we may be inside a palette command right now
  for (const Manifest &m : list_) {
    if (m.id == id) {
      emit message(on ? tr("Plugin enabled: %1").arg(m.name) : tr("Plugin disabled: %1").arg(m.name));
    }
  }
}

void PluginManager::reload() {
  list_.clear();
  QSet<QString> seen;
  const QDir d(dir());
  const QStringList folders = d.entryList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name | QDir::IgnoreCase);
  for (const QString &f : folders) {
    Manifest m = mango::plugins::loadManifest(d.filePath(f));
    if (seen.contains(m.id)) {
      m.error = tr("the id \"%1\" is already used by another plugin").arg(m.id);
      m.id += QLatin1Char('#') + f;
    }
    seen.insert(m.id);
    list_.push_back(m);
  }
  rebuildOverlays();
  QTimer::singleShot(0, this, &PluginManager::rebuildCommands);
}

void PluginManager::rebuildOverlays() {
  qDeleteAll(overlays_);
  overlays_.clear();
  for (const Manifest &m : std::as_const(list_)) {
    if (!m.ok() || !isEnabled(m.id)) {
      continue;
    }
    auto *o = new DecorationOverlay(m, host_, anchor_);
    if (!o->valid()) {
      delete o;
      continue;
    }
    o->show();
    o->raise();
    overlays_.insert(m.id, o);
  }
}

void PluginManager::rebuildCommands() {
  palette_->clearCommands(QStringLiteral("plugin."));
  for (const Manifest &m : std::as_const(list_)) {
    const QString id = m.id;
    const QString err = m.error;
    const QString hint = !m.ok() ? tr("error") : (isEnabled(id) ? tr("on") : tr("off"));
    palette_->registerCommand({QStringLiteral("plugin.") + id, tr("Plugin: ") + m.name, hint, [this, id, err] {
                                 if (!err.isEmpty()) {
                                   emit message(tr("Plugin cannot be used: %1").arg(err));
                                 } else {
                                   setEnabled(id, !isEnabled(id));
                                 }
                               }});
  }
}

// An example for a new user: a bouncing dot. The picture is drawn here, so there are no binary files in the repository.
void PluginManager::ensureExample() const {
  QSettings s;
  constexpr int kExampleVersion = 1;
  if (s.value(QStringLiteral("plugins/exampleVersion"), 0).toInt() >= kExampleVersion) {
    return; // made once: a deleted example does not come back
  }
  s.setValue(QStringLiteral("plugins/exampleVersion"), kExampleVersion);
  const QString folder = dir() + QStringLiteral("/example-dot");
  if (QFileInfo::exists(folder)) {
    return;
  }
  QDir().mkpath(folder);

  constexpr int kFrames = 8;
  constexpr int kCell = 64;
  QImage img(kCell * kFrames, kCell, QImage::Format_ARGB32_Premultiplied);
  img.fill(Qt::transparent);
  QPainter p(&img);
  p.setRenderHint(QPainter::Antialiasing);
  p.setPen(Qt::NoPen);
  for (int i = 0; i < kFrames; ++i) {
    const double up = std::abs(std::sin(M_PI * i / kFrames)); // 0 on the floor, 1 at the top
    const double cx = i * kCell + kCell / 2.0;
    p.setBrush(QColor(255, 255, 255, static_cast<int>(70 - 45 * up))); // the shadow shrinks as the dot rises
    p.drawEllipse(QPointF(cx, kCell - 7), 14 - 6 * up, 3.5 - 1.5 * up);
    p.setBrush(QColor(0xD7, 0x19, 0x21));
    p.drawEllipse(QPointF(cx, kCell - 20 - 30 * up), 10, 10);
  }
  p.end();
  img.save(folder + QStringLiteral("/dot.png"), "PNG");

  QFile f(folder + QStringLiteral("/plugin.ini"));
  if (f.open(QIODevice::WriteOnly | QIODevice::Text)) {
    f.write(QStringLiteral(R"EBPLUGIN(# Ebony plugin. Full guide: docs/PLUGINS.md in the repository.
# A plugin is a folder in ~/.config/ebony/plugins/ with this file. Plugins are off until you turn them on:
# Ctrl+K, then "Plugin: Bouncing Dot". Copy this folder to make your own.

[plugin]
name        = Bouncing Dot
version     = 1.0
author      = Ebony
type        = decoration      # a picture or an animation in a corner of the window; it runs no code
description = A red dot that bounces in the corner.

[decoration]
image   = dot.png             # a sprite sheet inside this folder (png, webp or jpg)
frames  = 8                   # how many frames the picture holds (1-512)
columns = 8                   # frames per row; 0 = all frames in one row
fps     = 12                  # 1-30
size    = 64                  # height on the screen, px (16-400)
corner  = bottom-right        # top-left | top-right | bottom-left | bottom-right
margin  = 16                  # distance from the edge, px (0-200)
opacity = 0.9                 # 0.05-1
)EBPLUGIN")
                .toUtf8());
  }
}