#include <QDir>
#include <QFile>
#include <cstring>
#include <dirent.h>
#include <sys/stat.h>
#include <vector>
#include "Tags.hpp"
#include <QCache>
#include <QDateTime>
#include <QFile>
#include <QHash>
#include <QSettings>
#include <QUrl>
#include <cerrno>
#include <sys/xattr.h>

namespace mango::tags {
namespace {
constexpr const char *kAttr = "user.xdg.tags";
constexpr qint64 kTtlMs = 2000;
constexpr ssize_t kMaxBytes = 65536;

struct Entry {
  QStringList tags;
  qint64 at = 0;
};

QCache<QString, Entry> &cache() {
  static QCache<QString, Entry> c(4000);
  return c;
}

QStringList parse(const QByteArray &raw) {
  QStringList out;
  for (const QByteArray &part : raw.split(',')) {
    const QString t = QString::fromUtf8(part).trimmed();
    if (!t.isEmpty() && !out.contains(t)) {
      out << t;
    }
  }
  return out;
}

QHash<QString, QColor> &colors() {
  static QHash<QString, QColor> c = [] {
    QHash<QString, QColor> out;
    QSettings s;
    s.beginGroup(QStringLiteral("tags/colors"));
    const QStringList keys = s.childKeys();
    for (const QString &k : keys) {
      const QColor v(s.value(k).toString());
      if (v.isValid()) {
        out.insert(QUrl::fromPercentEncoding(k.toUtf8()), v);
      }
    }
    return out;
  }();
  return c;
}

// The same name gets the same color in every run (qHash of a string is different in every process).
quint32 stableHash(const QString &s) {
  quint32 h = 2166136261u;
  const QByteArray b = s.toUtf8();
  for (const char ch : b) {
    h = (h ^ static_cast<quint8>(ch)) * 16777619u;
  }
  return h;
}
} // namespace

QString cleanName(const QString &name) {
  QString t = name;
  t.remove(QLatin1Char(','));
  t.remove(QLatin1Char('\n'));
  return t.trimmed();
}

QStringList readNow(const QString &path) {
  const QByteArray p = QFile::encodeName(path);
  QByteArray buf(256, '\0');
  for (;;) {
    const ssize_t n = ::lgetxattr(p.constData(), kAttr, buf.data(), static_cast<size_t>(buf.size()));
    if (n >= 0) {
      buf.resize(n);
      return parse(buf);
    }
    if (errno != ERANGE) {
      return {}; // no attribute, no support or no access
    }
    const ssize_t need = ::lgetxattr(p.constData(), kAttr, nullptr, 0);
    if (need <= 0 || need > kMaxBytes) {
      return {};
    }
    buf.resize(need);
  }
}

QStringList read(const QString &path) {
  const qint64 now = QDateTime::currentMSecsSinceEpoch();
  if (const Entry *e = cache().object(path); e != nullptr && now - e->at < kTtlMs) {
    return e->tags;
  }
  auto *e = new Entry{readNow(path), now};
  const QStringList result = e->tags;
  cache().insert(path, e);
  return result;
}

bool write(const QString &path, const QStringList &tags) {
  QStringList clean;
  for (const QString &t : tags) {
    const QString c = cleanName(t);
    if (!c.isEmpty() && !clean.contains(c)) {
      clean << c;
    }
  }
  const QByteArray p = QFile::encodeName(path);
  int rc = 0;
  if (clean.isEmpty()) {
    rc = ::lremovexattr(p.constData(), kAttr);
    if (rc != 0 && errno == ENODATA) {
      rc = 0; // there was nothing to remove
    }
  } else {
    const QByteArray v = clean.join(QLatin1Char(',')).toUtf8();
    rc = ::lsetxattr(p.constData(), kAttr, v.constData(), static_cast<size_t>(v.size()), 0);
  }
  cache().remove(path);
  return rc == 0;
}

QColor color(const QString &tag) {
  const QString key = tag.toLower();
  const auto it = colors().constFind(key);
  if (it != colors().constEnd()) {
    return it.value();
  }
  static const QHash<QString, QColor> named = {
      {QStringLiteral("red"), QColor(0xE0, 0x6C, 0x75)},    {QStringLiteral("orange"), QColor(0xD1, 0x9A, 0x66)},
      {QStringLiteral("yellow"), QColor(0xE5, 0xC0, 0x7B)}, {QStringLiteral("green"), QColor(0x98, 0xC3, 0x79)},
      {QStringLiteral("blue"), QColor(0x61, 0xAF, 0xEF)},   {QStringLiteral("purple"), QColor(0xC6, 0x78, 0xDD)},
      {QStringLiteral("gray"), QColor(0xA0, 0xA8, 0xB0)}};
  if (const auto n = named.constFind(key); n != named.constEnd()) {
    return n.value();
  }
  static const QColor palette[] = {QColor(0xE0, 0x6C, 0x75), QColor(0xD1, 0x9A, 0x66), QColor(0xE5, 0xC0, 0x7B),
                                   QColor(0x98, 0xC3, 0x79), QColor(0x56, 0xB6, 0xC2), QColor(0x61, 0xAF, 0xEF),
                                   QColor(0xC6, 0x78, 0xDD), QColor(0xA0, 0xA8, 0xB0)};
  return palette[stableHash(key) % (sizeof(palette) / sizeof(palette[0]))];
}

void setColor(const QString &tag, const QColor &c) {
  const QString key = tag.toLower();
  colors().insert(key, c);
  QSettings().setValue(QStringLiteral("tags/colors/") + QString::fromLatin1(QUrl::toPercentEncoding(key)), c.name());
}

QStringList known() {
  const QSettings s;
  if (s.contains(QStringLiteral("tags/known"))) {
    return s.value(QStringLiteral("tags/known")).toStringList();
  }
  return {QStringLiteral("Red"),    QStringLiteral("Orange"), QStringLiteral("Yellow"), QStringLiteral("Green"),
          QStringLiteral("Blue"),   QStringLiteral("Purple"), QStringLiteral("Gray")};
}

void removeKnown(const QString &tag) {
  QStringList l;
  for (const QString &x : known()) {
    if (x.compare(tag, Qt::CaseInsensitive) != 0) {
      l << x;
    }
  }
  QSettings().setValue(QStringLiteral("tags/known"), l);
}

void addKnown(const QString &tag) {
  const QString t = cleanName(tag);
  if (t.isEmpty()) {
    return;
  }
  QStringList l = known();
  for (const QString &x : l) {
    if (x.compare(t, Qt::CaseInsensitive) == 0) {
      return;
    }
  }
  l << t;
  QSettings().setValue(QStringLiteral("tags/known"), l);
}

void find(const QString &root, const QString &tag, std::stop_token st,
          const std::function<void(const QString &path, bool isDir)> &hit,
          const std::function<void(std::uint64_t scanned)> &tick) {
  std::uint64_t seen = 0;
  std::vector<QByteArray> stack{QFile::encodeName(QDir::cleanPath(root))};
  while (!stack.empty() && !st.stop_requested()) {
    const QByteArray dir = std::move(stack.back());
    stack.pop_back();
    DIR *d = opendir(dir.constData());
    if (d == nullptr) {
      continue;
    }
    while (const dirent *e = readdir(d)) {
      if (st.stop_requested()) {
        break;
      }
      const char *n = e->d_name;
      if (n[0] == '.' && (n[1] == 0 || (n[1] == '.' && n[2] == 0))) {
        continue;
      }
      QByteArray child = dir;
      child += '/';
      child += n;
      unsigned char type = e->d_type;
      if (type == DT_UNKNOWN) {
        struct stat sb {};
        if (lstat(child.constData(), &sb) == 0) {
          type = S_ISDIR(sb.st_mode) ? DT_DIR : (S_ISLNK(sb.st_mode) ? DT_LNK : DT_REG);
        }
      }
      const bool isDir = type == DT_DIR;
      if (tick && (++seen & 0x7FF) == 0) {
        tick(seen);
      }
      const QString path = QFile::decodeName(child);
      if (readNow(path).contains(tag, Qt::CaseInsensitive)) {
        hit(path, isDir);
      }
      if (isDir && n[0] != '.' && std::strcmp(n, "node_modules") != 0 && std::strcmp(n, "__pycache__") != 0) {
        stack.push_back(child);
      }
    }
    closedir(d);
  }
}
} // namespace mango::tags
