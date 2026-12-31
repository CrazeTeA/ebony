#include "Plugins.hpp"
#include "CommandPalette.hpp"
#include "Anim.hpp"
#include "CloseButton.hpp"
#include "FileSystemPane.hpp"
#include "PluginService.hpp"
#include "Theme.hpp"
#include <QJsonArray>
#include <QDesktopServices>
#include <QDir>
#include <QEvent>
#include <QFile>
#include <QFileInfo>
#include <QImage>
#include <QImageReader>
#include <QKeySequence>
#include <QMap>
#include <QMenu>
#include <QMessageBox>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QPushButton>
#include <QVBoxLayout>
#include <functional>
#include <QPainter>
#include <QProcess>
#include <QRegularExpression>
#include <QSet>
#include <QSettings>
#include <QShortcut>
#include <QStandardPaths>
#include <QTimer>
#include <QUrl>
#include <algorithm>
#include <cmath>
#include <memory>

using mango::plugins::Command;
using mango::plugins::Context;
using mango::plugins::Corner;
using mango::plugins::Manifest;

namespace {
// A card over the window, like the other cards (settings, password): the theme and the blur work for it.
class PermissionCard : public QFrame {
 public:
  PermissionCard(QWidget *host, const QString &title, const QString &html, const QString &acceptLabel,
                 const QString &cancelLabel, std::function<void()> onAccept)
      : QFrame(host), host_(host), onAccept_(std::move(onAccept)) {
    setObjectName(QStringLiteral("Overlay"));
    setProperty("permissionCard", true);
    setFocusPolicy(Qt::StrongFocus);
    setFixedWidth(std::clamp(host->width() / 2, 380, 560));

    auto *root = new QVBoxLayout(this);
    root->setContentsMargins(16, 12, 10, 14);
    root->setSpacing(10);

    auto *header = new QHBoxLayout;
    auto *titleLabel = new QLabel(title);
    QFont f = titleLabel->font();
    f.setBold(true);
    titleLabel->setFont(f);
    auto *closeBtn = new CloseButton;
    closeBtn->setFixedSize(24, 24);
    closeBtn->setFocusPolicy(Qt::NoFocus);
    connect(closeBtn, &QAbstractButton::clicked, this, [this] { dismiss(); });
    header->addWidget(titleLabel, 1);
    header->addWidget(closeBtn, 0, Qt::AlignTop);
    root->addLayout(header);

    auto *body = new QLabel(html);
    body->setTextFormat(Qt::RichText);
    body->setWordWrap(true);
    body->setContentsMargins(0, 0, 6, 0);
    root->addWidget(body);

    auto *buttons = new QHBoxLayout;
    buttons->addStretch(1);
    auto *cancel = new QPushButton(cancelLabel);
    cancel->setFocusPolicy(Qt::NoFocus);
    auto *ok = new QPushButton(acceptLabel);
    ok->setObjectName(QStringLiteral("BannerAccept"));
    ok->setFocusPolicy(Qt::NoFocus);
    connect(cancel, &QPushButton::clicked, this, [this] { dismiss(); });
    connect(ok, &QPushButton::clicked, this, [this] { accept(); });
    buttons->addWidget(cancel);
    buttons->addWidget(ok);
    root->addLayout(buttons);

    host_->installEventFilter(this);
    layout()->activate();
    adjustSize();
    reposition();
    show();
    raise();
    mango::anim::appear(this);
    setFocus();
  }

 protected:
  void keyPressEvent(QKeyEvent *e) override {
    if (e->key() == Qt::Key_Escape) {
      dismiss();
      return;
    }
    QFrame::keyPressEvent(e); // Enter does not approve anything: permissions are approved with the button
  }

  bool eventFilter(QObject *o, QEvent *e) override {
    if (o == host_ && e->type() == QEvent::Resize) {
      reposition();
    }
    return QFrame::eventFilter(o, e);
  }

 private:
  void accept() {
    auto fn = std::move(onAccept_);
    dismiss();
    if (fn) {
      fn();
    }
  }

  void dismiss() {
    if (property("dismissing").toBool()) {
      return; // the card is already fading out
    }
    setProperty("dismissing", true);
    mango::anim::disappear(this, [this] {
      hide();
      deleteLater();
    });
  }

  void reposition() {
    move(std::max(8, (host_->width() - width()) / 2), std::max(8, (host_->height() - height()) / 3));
  }

  QWidget *host_;
  std::function<void()> onAccept_;
};
} // namespace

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

bool toBool(const QString &v, bool def) {
  const QString s = v.trimmed().toLower();
  if (s == QLatin1String("true") || s == QLatin1String("yes") || s == QLatin1String("on") || s == QLatin1String("1")) {
    return true;
  }
  if (s == QLatin1String("false") || s == QLatin1String("no") || s == QLatin1String("off") || s == QLatin1String("0")) {
    return false;
  }
  return def;
}

// A number from lo to hi from key (when it is there); returns an error text or "".
QString readInt(const QHash<QString, QString> &kv, const QString &key, int lo, int hi, int &dst) {
  if (!kv.contains(key)) {
    return {};
  }
  bool ok = false;
  const int v = kv.value(key).toInt(&ok);
  if (!ok || v < lo || v > hi) {
    return QStringLiteral("%1 must be a number from %2 to %3").arg(key.section(QLatin1Char('.'), -1)).arg(lo).arg(hi);
  }
  dst = v;
  return {};
}

QString parseDecoration(Manifest &m, const QHash<QString, QString> &kv) {
  const QString d = QStringLiteral("decoration.");
  QString err = readInt(kv, d + QStringLiteral("frames"), 1, 512, m.frames);
  if (err.isEmpty()) {
    err = readInt(kv, d + QStringLiteral("columns"), 0, 512, m.columns);
  }
  if (err.isEmpty()) {
    err = readInt(kv, d + QStringLiteral("fps"), 1, 30, m.fps);
  }
  if (err.isEmpty()) {
    err = readInt(kv, d + QStringLiteral("size"), 16, 400, m.size);
  }
  if (err.isEmpty()) {
    err = readInt(kv, d + QStringLiteral("margin"), 0, 200, m.margin);
  }
  if (!err.isEmpty()) {
    return err;
  }
  if (m.columns > m.frames) {
    return QStringLiteral("columns cannot be more than frames");
  }
  if (kv.contains(d + QStringLiteral("opacity"))) {
    bool ok = false;
    const double v = kv.value(d + QStringLiteral("opacity")).toDouble(&ok);
    if (!ok || v < 0.05 || v > 1.0) {
      return QStringLiteral("opacity must be a number from 0.05 to 1");
    }
    m.opacity = v;
  }
  const QString play = kv.value(d + QStringLiteral("play"), QStringLiteral("always")).toLower();
  if (play != QLatin1String("always") && play != QLatin1String("operation")) {
    return QStringLiteral("play must be always or operation");
  }
  m.play = play;
  const QString c = kv.value(d + QStringLiteral("corner"), QStringLiteral("bottom-right")).toLower();
  if (c == QLatin1String("top-left")) {
    m.corner = Corner::TopLeft;
  } else if (c == QLatin1String("top-right")) {
    m.corner = Corner::TopRight;
  } else if (c == QLatin1String("bottom-left")) {
    m.corner = Corner::BottomLeft;
  } else if (c == QLatin1String("bottom-right")) {
    m.corner = Corner::BottomRight;
  } else {
    return QStringLiteral("corner must be top-left, top-right, bottom-left or bottom-right");
  }

  // The picture stays inside the folder of the plugin: no absolute paths, no "..", no symlinks out of it.
  const QString img = kv.value(d + QStringLiteral("image"));
  if (img.isEmpty() || QDir::isAbsolutePath(img) || img.split(QLatin1Char('/')).contains(QStringLiteral(".."))) {
    return QStringLiteral("image must be a relative path inside the plugin folder");
  }
  const QFileInfo fi(m.dir + QLatin1Char('/') + img);
  const QString canon = fi.canonicalFilePath();
  if (canon.isEmpty() || !canon.startsWith(m.dir + QLatin1Char('/'))) {
    return QStringLiteral("image not found or outside the plugin folder");
  }
  const QString suffix = fi.suffix().toLower();
  if (suffix != QLatin1String("png") && suffix != QLatin1String("webp") && suffix != QLatin1String("jpg") &&
      suffix != QLatin1String("jpeg")) {
    return QStringLiteral("image must be png, webp or jpg");
  }
  if (fi.size() > kMaxImageBytes) {
    return QStringLiteral("image is larger than 16 MB");
  }
  const QSize sz = QImageReader(canon).size();
  if (!sz.isValid() || sz.width() > kMaxImageSide || sz.height() > kMaxImageSide) {
    return QStringLiteral("image cannot be read or is larger than 8192 px");
  }
  m.image = canon;
  return {};
}

QString parseAction(Manifest &m, const QHash<QString, QString> &kv) {
  const QString fr = kv.value(QStringLiteral("permissions.fs.read"), QStringLiteral("none")).toLower();
  const QString fw = kv.value(QStringLiteral("permissions.fs.write"), QStringLiteral("none")).toLower();
  if (fr != QLatin1String("none") && fr != QLatin1String("selection") && fr != QLatin1String("folder")) {
    return QStringLiteral("fs.read must be none, selection or folder");
  }
  if (fw != QLatin1String("none") && fw != QLatin1String("selection-folder") && fw != QLatin1String("folder")) {
    return QStringLiteral("fs.write must be none, selection-folder or folder");
  }
  m.fsRead = fr;
  m.fsWrite = fw;
  m.network = toBool(kv.value(QStringLiteral("permissions.network")), false);

  QMap<QString, QHash<QString, QString>> cmds; // id -> fields
  for (auto it = kv.cbegin(); it != kv.cend(); ++it) {
    if (!it.key().startsWith(QLatin1String("command."))) {
      continue;
    }
    const QStringList parts = it.key().split(QLatin1Char('.'));
    if (parts.size() != 3) {
      return QStringLiteral("a command id may not contain dots: %1").arg(it.key());
    }
    cmds[parts[1]].insert(parts[2], it.value());
  }
  // [service]: a program that runs in the background and gets events (see docs/PLUGINS.md)
  const QString svcRun = kv.value(QStringLiteral("service.run")).trimmed();
  if (!svcRun.isEmpty()) {
    m.service.argv = QProcess::splitCommand(svcRun);
    if (m.service.argv.isEmpty()) {
      return QStringLiteral("service: run is empty");
    }
    const QString prog = m.service.argv.first();
    if (prog.startsWith(QLatin1String("./"))) {
      const QFileInfo pf(m.dir + QLatin1Char('/') + prog.mid(2));
      const QString canon = pf.canonicalFilePath();
      if (canon.isEmpty() || !pf.isFile() || !canon.startsWith(m.dir + QLatin1Char('/'))) {
        return QStringLiteral("service: %1 is not a file inside the plugin folder").arg(prog);
      }
      m.service.programPath = canon;
    } else if (prog.contains(QLatin1Char('/'))) {
      return QStringLiteral("service: run must start with ./ (a file of the plugin) or a program name");
    }
    static const QStringList knownEvents{QStringLiteral("folder.changed"), QStringLiteral("selection.changed"),
                                         QStringLiteral("operation.finished"), QStringLiteral("theme.changed")};
    static const QStringList knownApi{QStringLiteral("notify"), QStringLiteral("navigate"), QStringLiteral("context")};
    const QStringList evs = kv.value(QStringLiteral("service.events")).split(QLatin1Char(','), Qt::SkipEmptyParts);
    for (const QString &raw : evs) {
      const QString e = raw.trimmed().toLower();
      if (!knownEvents.contains(e)) {
        return QStringLiteral("service: unknown event \"%1\"").arg(e);
      }
      if (!m.service.events.contains(e)) {
        m.service.events << e;
      }
    }
    const QStringList apis = kv.value(QStringLiteral("service.api")).split(QLatin1Char(','), Qt::SkipEmptyParts);
    for (const QString &raw : apis) {
      const QString a = raw.trimmed().toLower();
      if (!knownApi.contains(a)) {
        return QStringLiteral("service: unknown api method \"%1\"").arg(a);
      }
      if (!m.service.api.contains(a)) {
        m.service.api << a;
      }
    }
    m.service.events.sort();
    m.service.api.sort();
    m.service.present = true;
  }
  if (cmds.isEmpty() && !m.service.present) {
    return QStringLiteral("the plugin has no [command.<id>] or [service] section");
  }
  static const QRegularExpression idRe(QStringLiteral("^[a-z0-9][a-z0-9_-]{0,31}$"));
  static const QRegularExpression whenRe(
      QStringLiteral("^(any|file|dir|ext:[a-z0-9_+-]+(,[a-z0-9_+-]+)*)?$"));
  for (auto it = cmds.cbegin(); it != cmds.cend(); ++it) {
    const QString &id = it.key();
    const QHash<QString, QString> &f = it.value();
    if (!idRe.match(id).hasMatch()) {
      return QStringLiteral("bad command id \"%1\"").arg(id);
    }
    Command c;
    c.id = id;
    c.title = f.value(QStringLiteral("title")).trimmed();
    if (c.title.isEmpty() || c.title.size() > 60) {
      return QStringLiteral("command %1: title is missing or longer than 60 characters").arg(id);
    }
    c.argv = QProcess::splitCommand(f.value(QStringLiteral("run")).trimmed());
    if (c.argv.isEmpty()) {
      return QStringLiteral("command %1: run is empty").arg(id);
    }
    const QString prog = c.argv.first();
    if (prog.startsWith(QLatin1String("./"))) { // a file of the plugin, which must stay inside its folder
      const QFileInfo pf(m.dir + QLatin1Char('/') + prog.mid(2));
      const QString canon = pf.canonicalFilePath();
      if (canon.isEmpty() || !pf.isFile() || !canon.startsWith(m.dir + QLatin1Char('/'))) {
        return QStringLiteral("command %1: %2 is not a file inside the plugin folder").arg(id, prog);
      }
      c.programPath = canon;
    } else if (prog.contains(QLatin1Char('/'))) {
      return QStringLiteral("command %1: run must start with ./ (a file of the plugin) or a program name").arg(id);
    }
    for (int i = 1; i < c.argv.size(); ++i) {
      if (c.argv[i] == QLatin1String("{selection}")) {
        c.usesSelection = true;
      } else if (c.argv[i].contains(QLatin1String("{selection}"))) {
        return QStringLiteral("command %1: {selection} must be a separate word").arg(id);
      }
    }
    c.menu = f.value(QStringLiteral("menu"), QStringLiteral("none")).toLower();
    if (c.menu != QLatin1String("none") && c.menu != QLatin1String("selection") &&
        c.menu != QLatin1String("background") && c.menu != QLatin1String("both")) {
      return QStringLiteral("command %1: menu must be none, selection, background or both").arg(id);
    }
    const QString key = f.value(QStringLiteral("key")).trimmed();
    if (!key.isEmpty()) {
      const QKeySequence ks = QKeySequence::fromString(key);
      if (ks.isEmpty()) {
        return QStringLiteral("command %1: cannot read the shortcut \"%2\"").arg(id, key);
      }
      c.key = ks.toString(QKeySequence::PortableText);
    }
    c.when = f.value(QStringLiteral("when")).trimmed().toLower();
    if (!whenRe.match(c.when).hasMatch()) {
      return QStringLiteral("command %1: when must be file, dir or ext:png,jpg").arg(id);
    }
    c.palette = toBool(f.value(QStringLiteral("palette")), true);
    const QString out = f.value(QStringLiteral("output"), QStringLiteral("none")).toLower();
    if (out != QLatin1String("none") && out != QLatin1String("banner")) {
      return QStringLiteral("command %1: output must be none or banner").arg(id);
    }
    c.showOutput = out == QLatin1String("banner");
    if (f.contains(QStringLiteral("timeout"))) {
      bool ok = false;
      const int t = f.value(QStringLiteral("timeout")).toInt(&ok);
      if (!ok || t < 1 || t > 3600) {
        return QStringLiteral("command %1: timeout must be a number from 1 to 3600").arg(id);
      }
      c.timeout = t;
    }
    m.commands.push_back(c);
  }
  return {};
}
// type = script: Luau code that runs inside Ebony. Here only [script] main is checked.
QString parseScript(Manifest &m, const QHash<QString, QString> &kv) {
  constexpr qint64 kMaxScriptBytes = 1024 * 1024;
  const QString main = kv.value(QStringLiteral("script.main")).trimmed();
  if (main.isEmpty() || QDir::isAbsolutePath(main) || main.split(QLatin1Char('/')).contains(QStringLiteral(".."))) {
    return QStringLiteral("script: main must be a relative path inside the plugin folder");
  }
  const QFileInfo fi(m.dir + QLatin1Char('/') + main);
  const QString canon = fi.canonicalFilePath();
  if (canon.isEmpty() || !fi.isFile() || !canon.startsWith(m.dir + QLatin1Char('/'))) {
    return QStringLiteral("script: %1 is not a file inside the plugin folder").arg(main);
  }
  if (fi.suffix().toLower() != QLatin1String("luau")) {
    return QStringLiteral("script: main must be a .luau file");
  }
  if (fi.size() > kMaxScriptBytes) {
    return QStringLiteral("script: main is larger than 1 MB");
  }
  m.scriptMain = canon;
  return QStringLiteral("the Luau runtime is not built into this version yet"); // removed with the VM wrapper
}
} // namespace

Manifest loadManifest(const QString &dir) {
  Manifest m;
  const QFileInfo di(dir);
  m.dir = di.canonicalFilePath();
  const QString folder = di.fileName();
  m.id = folder.toLower();
  m.name = folder;

  const QHash<QString, QString> kv = readIni(m.dir + QStringLiteral("/plugin.ini"));
  if (kv.isEmpty()) {
    m.error = QStringLiteral("plugin.ini is missing or empty");
    return m;
  }
  static const QRegularExpression idRe(QStringLiteral("^[a-z0-9][a-z0-9._-]{0,63}$"));
  m.id = kv.value(QStringLiteral("plugin.id"), folder).toLower();
  if (!idRe.match(m.id).hasMatch()) {
    m.error = QStringLiteral("id may contain only a-z, 0-9, dot, dash and underscore");
    return m;
  }
  m.name = kv.value(QStringLiteral("plugin.name"), folder);
  m.version = kv.value(QStringLiteral("plugin.version"));
  m.author = kv.value(QStringLiteral("plugin.author"));
  m.description = kv.value(QStringLiteral("plugin.description"));
  m.type = kv.value(QStringLiteral("plugin.type")).toLower();
  if (m.type == QLatin1String("decoration")) {
    m.error = parseDecoration(m, kv);
  } else if (m.type == QLatin1String("action")) {
    m.error = parseAction(m, kv);
  } else if (m.type == QLatin1String("script")) {
    m.error = parseScript(m, kv);
  } else {
    m.error = QStringLiteral("unsupported type \"%1\"").arg(m.type);
  }
  return m;
}

bool matchesWhen(const QString &when, const QStringList &selection) {
  if (when.isEmpty() || when == QLatin1String("any")) {
    return true;
  }
  if (selection.isEmpty()) {
    return false;
  }
  if (when == QLatin1String("file") || when == QLatin1String("dir")) {
    const bool wantDir = when == QLatin1String("dir");
    for (const QString &p : selection) {
      if (QFileInfo(p).isDir() != wantDir) {
        return false;
      }
    }
    return true;
  }
  if (when.startsWith(QLatin1String("ext:"))) {
    const QStringList exts = when.mid(4).split(QLatin1Char(','), Qt::SkipEmptyParts);
    for (const QString &p : selection) {
      const QFileInfo fi(p);
      if (fi.isDir() || !exts.contains(fi.suffix().toLower())) {
        return false;
      }
    }
    return true;
  }
  return false;
}
} // namespace mango::plugins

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
  if (m.play == QLatin1String("always")) {
    timer_->start(); // "operation": started by setActive()
  }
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

void DecorationOverlay::setActive(bool on) {
  if (m_.play != QLatin1String("operation") || on == timer_->isActive()) {
    return;
  }
  if (on) {
    timer_->start();
  } else {
    timer_->stop();
    index_ = 0; // the first frame is the resting pose
    update();
  }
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

// ---------- The sandbox ----------


// bubblewrap arguments: a new user, pid, ipc, uts and network namespace (the network only if the plugin asks),
// the system read-only, an empty /tmp, and only the paths the plugin declared.
QStringList mango::plugins::sandboxArgs(const Manifest &m, const Context &ctx) {
  QStringList a{QStringLiteral("--unshare-all"), QStringLiteral("--die-with-parent"), QStringLiteral("--new-session"),
                QStringLiteral("--clearenv")};
  if (m.network) {
    a << QStringLiteral("--share-net");
  }
  const auto bind = [&a](const QString &flag, const QString &path) {
    if (!path.isEmpty() && path != QLatin1String("/") && QFileInfo::exists(path)) {
      a << flag << path << path;
    }
  };
  for (const QString &d : {QStringLiteral("bin"), QStringLiteral("lib"), QStringLiteral("lib64"), QStringLiteral("sbin")}) {
    const QString p = QStringLiteral("/") + d;
    const QFileInfo fi(p);
    if (fi.isSymLink()) {
      a << QStringLiteral("--symlink") << fi.symLinkTarget() << p; // merged /usr: /bin -> /usr/bin
    } else if (fi.isDir()) {
      a << QStringLiteral("--ro-bind") << p << p;
    }
  }
  a << QStringLiteral("--ro-bind") << QStringLiteral("/usr") << QStringLiteral("/usr");
  a << QStringLiteral("--ro-bind") << QStringLiteral("/etc") << QStringLiteral("/etc");
  a << QStringLiteral("--proc") << QStringLiteral("/proc") << QStringLiteral("--dev") << QStringLiteral("/dev");
  a << QStringLiteral("--tmpfs") << QStringLiteral("/tmp");
  bind(QStringLiteral("--ro-bind"), m.dir); // the plugin itself, read-only

  QStringList parents;
  for (const QString &s : ctx.selection) {
    const QString p = QFileInfo(s).absolutePath();
    if (!parents.contains(p)) {
      parents << p;
    }
  }
  if (m.fsRead == QLatin1String("selection")) {
    for (const QString &s : ctx.selection) {
      bind(QStringLiteral("--ro-bind"), s);
    }
  } else if (m.fsRead == QLatin1String("folder")) {
    bind(QStringLiteral("--ro-bind"), ctx.folder);
  }
  if (m.fsWrite == QLatin1String("selection-folder")) {
    for (const QString &p : std::as_const(parents)) {
      bind(QStringLiteral("--bind"), p);
    }
  } else if (m.fsWrite == QLatin1String("folder")) {
    bind(QStringLiteral("--bind"), ctx.folder);
  }

  const bool inFolder = m.fsRead == QLatin1String("folder") || m.fsWrite == QLatin1String("folder");
  a << QStringLiteral("--chdir") << (inFolder ? ctx.folder : QStringLiteral("/tmp"));
  a << QStringLiteral("--setenv") << QStringLiteral("PATH") << QStringLiteral("/usr/local/bin:/usr/bin:/bin");
  a << QStringLiteral("--setenv") << QStringLiteral("HOME") << QStringLiteral("/tmp");
  a << QStringLiteral("--setenv") << QStringLiteral("TMPDIR") << QStringLiteral("/tmp");
  a << QStringLiteral("--setenv") << QStringLiteral("LANG") << qEnvironmentVariable("LANG", QStringLiteral("C.UTF-8"));
  return a;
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
  FileSystemPane::menuExtender = [this](QMenu &menu, const QStringList &sel, const QString &folder) {
    extendMenu(menu, sel, folder);
  };
  selectionTimer_ = new QTimer(this); // the selection changes in bursts (rubber band, Shift+arrows)
  selectionTimer_->setSingleShot(true);
  selectionTimer_->setInterval(150);
  connect(selectionTimer_, &QTimer::timeout, this, [this] {
    const Context ctx = context_ ? context_() : Context();
    if (ctx.selection == lastSelection_) {
      return;
    }
    lastSelection_ = ctx.selection;
    QJsonArray paths;
    for (qsizetype i = 0; i < std::min<qsizetype>(ctx.selection.size(), 200); ++i) {
      paths.append(ctx.selection[i]);
    }
    dispatch(QStringLiteral("selection.changed"),
             jsonObject({{"paths", paths}, {"count", static_cast<int>(ctx.selection.size())}, {"folder", ctx.folder}}));
  });
  connect(&mango::theme::ThemeManager::instance(), &mango::theme::ThemeManager::changed, this,
          [this](const QString &name) { dispatch(QStringLiteral("theme.changed"), jsonObject({{"name", name}})); });
  reload();
}

PluginManager::~PluginManager() {
  FileSystemPane::menuExtender = nullptr;
  for (PluginService *s : std::as_const(services_)) {
    s->stop();
  }
}

QString PluginManager::dir() const {
  return QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation) + QStringLiteral("/ebony/plugins");
}

bool PluginManager::isEnabled(const QString &id) const {
  return QSettings().value(QStringLiteral("plugins/enabled")).toStringList().contains(id);
}

// Enabled and, for a plugin with code, approved with exactly the permissions it asks for now.
bool PluginManager::isActive(const Manifest &m) const {
  if (!m.ok() || !isEnabled(m.id)) {
    return false;
  }
  if (m.type != QLatin1String("action")) {
    return true;
  }
  return QSettings().value(QStringLiteral("plugins/approved/") + m.id).toString() == m.signature();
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
  rebuildShortcuts();
  rebuildServices(false);
  QTimer::singleShot(0, this, &PluginManager::rebuildCommands); // we may be inside a palette command right now
  for (const Manifest &m : std::as_const(list_)) {
    if (m.id == id) {
      emit message(on ? tr("Plugin enabled: %1").arg(m.name) : tr("Plugin disabled: %1").arg(m.name));
    }
  }
}

// The permissions are asked in a card inside the window; the plugin is approved and enabled by its button.
void PluginManager::confirmPermissions(const Manifest &m) {
  const auto readText = [&m]() {
    if (m.fsRead == QLatin1String("selection")) {
      return tr("the selected items");
    }
    return m.fsRead == QLatin1String("folder") ? tr("the current folder") : tr("nothing");
  };
  const auto writeText = [&m]() {
    if (m.fsWrite == QLatin1String("selection-folder")) {
      return tr("the folders that contain the selected items");
    }
    return m.fsWrite == QLatin1String("folder") ? tr("the current folder") : tr("nothing");
  };
  QString text = QStringLiteral("<b>") + m.name.toHtmlEscaped() + QStringLiteral("</b>");
  if (!m.author.isEmpty()) {
    text += tr(" by %1").arg(m.author.toHtmlEscaped());
  }
  text += QStringLiteral("<br>");
  if (!m.description.isEmpty()) {
    text += m.description.toHtmlEscaped() + QStringLiteral("<br>");
  }
  text += QStringLiteral("<br>") + tr("Commands:") + QStringLiteral("<ul>");
  for (const Command &c : m.commands) {
    text += QStringLiteral("<li>") + c.title.toHtmlEscaped() + QStringLiteral(": <tt>") +
            c.argv.join(QLatin1Char(' ')).toHtmlEscaped() + QStringLiteral("</tt></li>");
  }
  text += QStringLiteral("</ul>") + tr("It can read: %1").arg(readText()) + QStringLiteral("<br>") +
          tr("It can change: %1").arg(writeText()) + QStringLiteral("<br>") +
          tr("Network: %1").arg(m.network ? tr("yes") : tr("no")) + QStringLiteral("<br><br>");
  if (m.service.present) {
    text += tr("It also runs in the background: <tt>%1</tt><br>")
                .arg(m.service.argv.join(QLatin1Char(' ')).toHtmlEscaped());
    text += tr("Events it receives: %1")
                .arg(m.service.events.isEmpty() ? tr("none") : m.service.events.join(QStringLiteral(", "))) +
            QStringLiteral("<br>");
    text += tr("It may ask Ebony to: %1")
                .arg(m.service.api.isEmpty() ? tr("nothing") : m.service.api.join(QStringLiteral(", "))) +
            QStringLiteral("<br><br>");
  }
  if (QStandardPaths::findExecutable(QStringLiteral("bwrap")).isEmpty()) {
    text += tr("bubblewrap (bwrap) is not installed: the plugin will not run until you install it.");
  } else {
    text += tr("The commands run in a sandbox (bubblewrap) with only this access.");
  }

  const QObjectList kids = host_->children(); // one card at a time
  for (QObject *c : kids) {
    if (c->property("permissionCard").toBool()) {
      delete c;
    }
  }
  const QString id = m.id;
  const QString signature = m.signature();
  new PermissionCard(host_, tr("Enable plugin"), text, tr("Enable"), tr("Cancel (Esc)"), [this, id, signature] {
    QSettings().setValue(QStringLiteral("plugins/approved/") + id, signature);
    setEnabled(id, true);
  });
}

void PluginManager::requestToggle(const QString &id) {
  for (const Manifest &m : std::as_const(list_)) {
    if (m.id != id) {
      continue;
    }
    if (!m.ok()) {
      emit message(tr("Plugin cannot be used: %1").arg(m.error), 9000);
    } else if (isEnabled(id)) {
      setEnabled(id, false);
    } else if (m.type != QLatin1String("action")) {
      setEnabled(id, true);
    } else {
      confirmPermissions(m);
    }
    return;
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
  // A plugin that now asks for other permissions than the ones the user approved is switched off.
  QStringList revoked;
  QSettings s;
  QStringList enabled = s.value(QStringLiteral("plugins/enabled")).toStringList();
  for (const Manifest &m : std::as_const(list_)) {
    if (m.ok() && m.type == QLatin1String("action") && enabled.contains(m.id) &&
        s.value(QStringLiteral("plugins/approved/") + m.id).toString() != m.signature()) {
      enabled.removeAll(m.id);
      revoked << m.name;
    }
  }
  if (!revoked.isEmpty()) {
    s.setValue(QStringLiteral("plugins/enabled"), enabled);
    QTimer::singleShot(0, this, [this, revoked] {
      emit message(tr("Disabled: %1 asks for different permissions. Enable it again to review them.")
                       .arg(revoked.join(QStringLiteral(", "))),
                   9000);
    });
  }
  rebuildOverlays();
  rebuildShortcuts();
  rebuildServices(true); // "Plugins: reload" also restarts the services
  QTimer::singleShot(0, this, &PluginManager::rebuildCommands);
}

void PluginManager::rebuildOverlays() {
  qDeleteAll(overlays_);
  overlays_.clear();
  for (const Manifest &m : std::as_const(list_)) {
    if (m.type != QLatin1String("decoration") || !isActive(m)) {
      continue;
    }
    auto *o = new DecorationOverlay(m, host_, anchor_);
    if (!o->valid()) {
      delete o;
      continue;
    }
    o->show();
    o->raise();
    o->setActive(busy_);
    overlays_.insert(m.id, o);
  }
}

void PluginManager::rebuildShortcuts() {
  qDeleteAll(shortcuts_);
  shortcuts_.clear();
  QSet<QString> used;
  for (const Manifest &m : std::as_const(list_)) {
    if (m.type != QLatin1String("action") || !isActive(m)) {
      continue;
    }
    for (const Command &c : m.commands) {
      if (c.key.isEmpty() || used.contains(c.key)) {
        continue;
      }
      used.insert(c.key);
      auto *sc = new QShortcut(QKeySequence(c.key, QKeySequence::PortableText), host_);
      sc->setContext(Qt::ApplicationShortcut);
      connect(sc, &QShortcut::activated, this, [this, pid = m.id, cid = c.id] {
        runById(pid, cid, context_ ? context_() : Context());
      });
      shortcuts_.push_back(sc);
    }
  }
}

void PluginManager::rebuildCommands() {
  palette_->clearCommands(QStringLiteral("plugin."));
  for (const Manifest &m : std::as_const(list_)) {
    const QString id = m.id;
    const QString hint = !m.ok() ? tr("error") : (isActive(m) ? tr("on") : tr("off"));
    palette_->registerCommand({QStringLiteral("plugin.") + id, tr("Plugin: ") + m.name, hint, [this, id] {
                                 QTimer::singleShot(0, this, [this, id] { requestToggle(id); }); // it may show a card
                               }});
    if (m.type != QLatin1String("action") || !isActive(m)) {
      continue;
    }
    for (const Command &c : m.commands) {
      if (!c.palette) {
        continue;
      }
      palette_->registerCommand({QStringLiteral("plugin.") + id + QLatin1Char('.') + c.id, c.title, m.name,
                                 [this, id, cid = c.id] { runById(id, cid, context_ ? context_() : Context()); }});
    }
  }
  if (QStandardPaths::findExecutable(QStringLiteral("bwrap")).isEmpty()) { // the way out when bubblewrap is missing
    const bool allow = QSettings().value(QStringLiteral("plugins/allowUnsandboxed"), false).toBool();
    palette_->registerCommand({QStringLiteral("plugin.-sandbox"), tr("Plugins: run without sandbox"),
                               allow ? tr("on") : tr("off"), [this, allow] {
                                 QTimer::singleShot(0, this, [this, allow] {
                                   if (!allow && QMessageBox::warning(host_, tr("Run without sandbox"),
                                                                      tr("Without bubblewrap, plugin commands run with all "
                                                                         "your access rights. Allow it?"),
                                                                      QMessageBox::Yes | QMessageBox::No,
                                                                      QMessageBox::No) != QMessageBox::Yes) {
                                     return;
                                   }
                                   QSettings().setValue(QStringLiteral("plugins/allowUnsandboxed"), !allow);
                                   emit message(allow ? tr("Plugins need a sandbox again") : tr("Plugins run without sandbox"));
                                   QTimer::singleShot(0, this, &PluginManager::rebuildCommands);
                                 });
                               }});
  }
}

void PluginManager::extendMenu(QMenu &menu, const QStringList &selection, const QString &folder) {
  const bool onItem = !selection.isEmpty();
  bool first = true;
  for (const Manifest &m : std::as_const(list_)) {
    if (m.type != QLatin1String("action") || !isActive(m)) {
      continue;
    }
    for (const Command &c : m.commands) {
      const bool wantItem = c.menu == QLatin1String("selection") || c.menu == QLatin1String("both");
      const bool wantBackground = c.menu == QLatin1String("background") || c.menu == QLatin1String("both");
      if (onItem ? !wantItem : !wantBackground) {
        continue;
      }
      if (onItem && !mango::plugins::matchesWhen(c.when, selection)) {
        continue;
      }
      if (first) {
        menu.addSeparator();
        first = false;
      }
      const Context ctx{selection, folder};
      menu.addAction(c.title, this, [this, pid = m.id, cid = c.id, ctx] { runById(pid, cid, ctx); });
    }
  }
}

void PluginManager::runById(const QString &pluginId, const QString &commandId, const Context &ctx) {
  for (const Manifest &m : std::as_const(list_)) {
    if (m.id != pluginId || !isActive(m)) {
      continue;
    }
    for (const Command &c : m.commands) {
      if (c.id != commandId) {
        continue;
      }
      if (!mango::plugins::matchesWhen(c.when, ctx.selection)) {
        emit message(tr("%1: does not apply to the selected items").arg(c.title), 5000);
        return;
      }
      runCommand(m, c, ctx);
      return;
    }
  }
}

void PluginManager::runCommand(const Manifest &m, const Command &c, const Context &ctx) {
  if (c.usesSelection && ctx.selection.isEmpty()) {
    emit message(tr("%1: select something first").arg(c.title), 5000);
    return;
  }
  if (!QFileInfo(ctx.folder).isDir()) {
    emit message(tr("%1: not available in this place").arg(c.title), 5000);
    return;
  }
  QStringList args; // no shell: every word is one argument
  for (int i = 1; i < c.argv.size(); ++i) {
    if (c.argv[i] == QLatin1String("{selection}")) {
      args += ctx.selection;
    } else {
      QString w = c.argv[i];
      w.replace(QLatin1String("{folder}"), ctx.folder);
      w.replace(QLatin1String("{plugin}"), m.dir);
      args << w;
    }
  }
  const QString prog = c.programPath.isEmpty() ? c.argv.first() : c.programPath;
  const QString bwrap = QStandardPaths::findExecutable(QStringLiteral("bwrap"));
  QString exe;
  QStringList full;
  if (!bwrap.isEmpty()) {
    exe = bwrap;
    full = sandboxArgs(m, ctx);
    full << QStringLiteral("--") << prog;
    full += args;
  } else if (QSettings().value(QStringLiteral("plugins/allowUnsandboxed"), false).toBool()) {
    exe = prog;
    full = args;
  } else {
    emit message(tr("%1: bubblewrap (bwrap) is not installed, so the plugin cannot run safely. Install it, or allow "
                    "plugins without sandbox in the palette.")
                     .arg(c.title),
                 12000);
    return;
  }

  auto *p = new QProcess(this);
  p->setProgram(exe);
  p->setArguments(full);
  p->setProcessChannelMode(QProcess::MergedChannels);
  p->setStandardInputFile(QProcess::nullDevice());
  if (bwrap.isEmpty()) {
    p->setWorkingDirectory(ctx.folder);
  }
  const auto tail = std::make_shared<QByteArray>(); // only the end of the output is kept
  const auto timedOut = std::make_shared<bool>(false);
  connect(p, &QProcess::readyRead, this, [p, tail] {
    tail->append(p->readAll());
    if (tail->size() > 4096) {
      *tail = tail->right(4096);
    }
  });
  QTimer::singleShot(c.timeout * 1000, p, [p, timedOut] {
    if (p->state() != QProcess::NotRunning) {
      *timedOut = true;
      p->kill();
    }
  });
  connect(p, &QProcess::errorOccurred, this, [this, p, title = c.title](QProcess::ProcessError e) {
    if (e == QProcess::FailedToStart) {
      emit message(tr("%1: could not start (%2)").arg(title, p->errorString()), 9000);
      p->deleteLater();
    }
  });
  connect(p, &QProcess::finished, this,
          [this, p, tail, timedOut, title = c.title, show = c.showOutput](int code, QProcess::ExitStatus st) {
            p->deleteLater();
            if (*timedOut) {
              emit message(tr("%1: stopped, it ran too long").arg(title), 9000);
              return;
            }
            const QStringList lines = QString::fromUtf8(*tail).split(QLatin1Char('\n'), Qt::SkipEmptyParts);
            if (st == QProcess::NormalExit && code == 0) {
              if (show && !lines.isEmpty()) {
                emit message(lines.mid(std::max<qsizetype>(0, lines.size() - 6)).join(QLatin1Char('\n')).left(600), 12000);
              } else {
                emit message(tr("%1: done").arg(title));
              }
              return;
            }
            const QString last = lines.isEmpty() ? QString() : lines.last().trimmed().left(200);
            emit message(last.isEmpty() ? tr("%1: failed (code %2)").arg(title).arg(code)
                                        : tr("%1: failed (code %2): %3").arg(title).arg(code).arg(last),
                         9000);
          });
  emit message(tr("%1: running…").arg(c.title));
  p->start();
}

// Examples for a new user. The picture is drawn here, so there are no binary files in the repository.
void PluginManager::ensureExample() const {
  QSettings s;
  constexpr int kExampleVersion = 3; // 1 = the bouncing dot, 2 = the checksum plugin, 3 = a service
  const int have = s.value(QStringLiteral("plugins/exampleVersion"), 0).toInt();
  if (have >= kExampleVersion) {
    return; // made once: a deleted example does not come back
  }
  s.setValue(QStringLiteral("plugins/exampleVersion"), kExampleVersion);

  if (have < 1 && !QFileInfo::exists(dir() + QStringLiteral("/example-dot"))) {
    const QString folder = dir() + QStringLiteral("/example-dot");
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
play = always                  # always | operation: moves only while files are copied, moved or deleted
)EBPLUGIN")
                  .toUtf8());
    }
  }

  const QString sum = dir() + QStringLiteral("/example-checksum");
  if (!QFileInfo::exists(sum)) {
    QDir().mkpath(sum);
    QFile f(sum + QStringLiteral("/plugin.ini"));
    if (f.open(QIODevice::WriteOnly | QIODevice::Text)) {
      f.write(QStringLiteral(R"EBPLUGIN(# Ebony plugin with commands. Full guide: docs/PLUGINS.md in the repository.
# Commands run in a sandbox (bubblewrap) with only the access listed in [permissions].
# Turn it on from the command palette (Ctrl+K, "Plugin: Checksum"): Ebony shows these permissions first.

[plugin]
name        = Checksum
version     = 1.0
author      = Ebony
type        = action
description = Shows the SHA-256 checksum of the selected files.

[permissions]
fs.read  = selection          # none | selection | folder
fs.write = none               # none | selection-folder | folder
network  = false

[command.sha256]
title   = SHA-256 checksum
run     = sha256sum {selection}   # no shell: every word is one argument; {selection} = the selected paths, {folder} = the current folder
menu    = selection               # none | selection | background | both: where it appears in the context menu
when    = file                    # file | dir | ext:png,jpg ; empty = anything
palette = true                    # also in the command palette
output  = banner                  # none | banner: show the last lines the command printed
# key     = Ctrl+Alt+H            # a shortcut (it must not clash with a built-in one)
# timeout = 300                   # seconds, 1-3600
)EBPLUGIN")
                  .toUtf8());
    }
  }

  const QString ev = dir() + QStringLiteral("/example-events");
  if (have < 3 && !QFileInfo::exists(ev)) {
    QDir().mkpath(ev);
    QFile ini(ev + QStringLiteral("/plugin.ini"));
    if (ini.open(QIODevice::WriteOnly | QIODevice::Text)) {
      ini.write(QStringLiteral(R"EBPLUGIN(# Ebony plugin with a service. Full guide: docs/PLUGINS.md in the repository.
# The service starts when the plugin is enabled (Ctrl+K, "Plugin: Selection Watcher"), runs in the sandbox and
# talks to Ebony in JSON lines on stdin / stdout. Ebony shows what it may receive and do before you enable it.

[plugin]
name        = Selection Watcher
version     = 1.0
author      = Ebony
type        = action
description = Shows a notice when 50 or more items are selected. An example of a plugin with a service.

[service]
run    = python3 {plugin}/service.py   # {plugin} is the plugin folder
events = selection.changed            # folder.changed, selection.changed, operation.finished, theme.changed
api    = notify                       # what it may ask Ebony to do: notify, navigate, context
)EBPLUGIN")
                    .toUtf8());
    }
    QFile py(ev + QStringLiteral("/service.py"));
    if (py.open(QIODevice::WriteOnly | QIODevice::Text)) {
      py.write(QStringLiteral(R"EBPLUGIN(#!/usr/bin/env python3
# An Ebony service plugin: one JSON object per line on stdin (from Ebony) and stdout (to Ebony).
import json
import sys


def send(obj):
    sys.stdout.write(json.dumps(obj) + "\n")
    sys.stdout.flush()


for line in sys.stdin:
    try:
        msg = json.loads(line)
    except ValueError:
        continue
    kind = msg.get("type")
    if kind == "shutdown":
        break
    if kind == "event" and msg.get("event") == "selection.changed":
        count = msg["data"].get("count", 0)
        if count >= 50:
            send({"type": "request", "id": 1, "method": "notify",
                  "params": {"text": "%d items selected" % count, "ms": 2500}})
)EBPLUGIN")
                   .toUtf8());
    }
  }
}


// ---------- Services and events ----------

// Starts the services of the enabled plugins and stops the others; restart = start them all again.
void PluginManager::rebuildServices(bool restart) {
  QSet<QString> want;
  for (const Manifest &m : std::as_const(list_)) {
    if (m.type == QLatin1String("action") && m.service.present && isActive(m)) {
      want.insert(m.id);
    }
  }
  for (auto it = services_.begin(); it != services_.end();) {
    if (restart || !want.contains(it.key())) {
      it.value()->stop(); // deletes itself when the process is gone
      it = services_.erase(it);
    } else {
      ++it;
    }
  }
  for (const Manifest &m : std::as_const(list_)) {
    if (!want.contains(m.id) || services_.contains(m.id)) {
      continue;
    }
    auto *s = new PluginService(m, this);
    connect(s, &PluginService::request, this, &PluginManager::onServiceRequest);
    connect(s, &PluginService::problem, this, [this](const QString &t) { emit message(t, 9000); });
    services_.insert(m.id, s);
    s->start();
  }
}

void PluginManager::dispatch(const QString &event, const QJsonObject &data) {
  for (PluginService *s : std::as_const(services_)) {
    if (s->wants(event)) {
      s->sendEvent(event, data);
    }
  }
}

void PluginManager::folderChanged(const QString &folder) {
  if (!services_.isEmpty()) {
    dispatch(QStringLiteral("folder.changed"), jsonObject({{"path", folder}}));
  }
}

void PluginManager::selectionMayHaveChanged() {
  if (!services_.isEmpty()) {
    selectionTimer_->start();
  }
}

void PluginManager::setBusy(bool busy) {
  if (busy_ == busy) {
    return;
  }
  busy_ = busy;
  for (DecorationOverlay *o : std::as_const(overlays_)) {
    o->setActive(busy);
  }
}

void PluginManager::operationFinished(bool ok, const QString &summary) {
  if (!services_.isEmpty()) {
    dispatch(QStringLiteral("operation.finished"), jsonObject({{"ok", ok}, {"summary", summary.left(500)}}));
  }
}

void PluginManager::onServiceRequest(const QString &pluginId, qint64 id, const QString &method,
                                     const QJsonObject &params) {
  PluginService *s = services_.value(pluginId);
  if (s == nullptr) {
    return;
  }
  if (!s->allows(method)) {
    s->respond(id, false, tr("not allowed: %1").arg(method));
    return;
  }
  QString name = pluginId;
  for (const Manifest &m : std::as_const(list_)) {
    if (m.id == pluginId) {
      name = m.name;
    }
  }
  if (method == QLatin1String("notify")) {
    const QString text = params.value(QStringLiteral("text")).toString().left(500);
    if (text.isEmpty()) {
      s->respond(id, false, tr("text is empty"));
      return;
    }
    const int ms = std::clamp(params.value(QStringLiteral("ms")).toInt(3500), 500, 30000);
    emit message(name + QStringLiteral(": ") + text, ms); // always with the name: it cannot pose as Ebony
    s->respond(id, true, true);
  } else if (method == QLatin1String("navigate")) {
    const QString path = params.value(QStringLiteral("path")).toString();
    if (!QDir::isAbsolutePath(path) || !QFileInfo(path).isDir() || !navigate_) {
      s->respond(id, false, tr("not an existing folder"));
      return;
    }
    navigate_(QDir::cleanPath(path));
    s->respond(id, true, true);
  } else if (method == QLatin1String("context")) {
    const Context ctx = context_ ? context_() : Context();
    QJsonArray sel;
    for (qsizetype i = 0; i < std::min<qsizetype>(ctx.selection.size(), 200); ++i) {
      sel.append(ctx.selection[i]);
    }
    s->respond(id, true, jsonObject({{"folder", ctx.folder}, {"selection", sel}}));
  } else {
    s->respond(id, false, tr("unknown method"));
  }
}