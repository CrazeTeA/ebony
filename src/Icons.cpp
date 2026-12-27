#include "Icons.hpp"
#include "Settings.hpp"
#include "Theme.hpp"
#include <QDir>
#include <QFileInfo>
#include <QIcon>
#include <QImage>
#include <QPixmap>
#include <QSettings>
#include <algorithm>
#include <QHash>
#include <QPainter>
#include <QPolygonF>
#include <QStringList>

namespace mango::icons {
static void paintBuiltin(QPainter *p, Kind kind, const QRect &r);
namespace {
const QColor kBlue{0x7A, 0xA2, 0xF7};
const QColor kOrange{0xE0, 0xAF, 0x68};
const QColor kYellow{0xE5, 0xC0, 0x7B};
const QColor kPurple{0xBB, 0x9A, 0xF7};
const QColor kPink{0xF7, 0x76, 0x8E};
const QColor kTeal{0x7D, 0xCF, 0xFF};
const QColor kGreen{0x9E, 0xCE, 0x6A};

QPolygonF poly(std::initializer_list<QPointF> pts) {
  QPolygonF pg;
  for (const QPointF &pt : pts) {
    pg << pt;
  }
  return pg;
}
} // namespace

Kind kindForSuffix(const QString &s) {
  static const QHash<QString, Kind> map = [] {
    QHash<QString, Kind> m;
    const auto add = [&m](Kind k, const QString &list) {
      for (const QString &ext : list.split(QLatin1Char(' '), Qt::SkipEmptyParts)) {
        m.insert(ext, k);
      }
    };
    add(Kind::Code, QStringLiteral("c cc cpp cxx h hh hpp hxx py rs js ts jsx tsx java kt go cs "
                                   "sh bash zsh lua rb php cmake qml html css json xml sql"));
    add(Kind::Text, QStringLiteral("txt md rst log"));
    add(Kind::Image, QStringLiteral("png jpg jpeg gif bmp webp svg ico avif tif tiff"));
    add(Kind::Archive, QStringLiteral("zip tar gz xz bz2 zst 7z rar tgz iso"));
    add(Kind::Audio, QStringLiteral("mp3 flac ogg wav opus m4a"));
    add(Kind::Video, QStringLiteral("mp4 mkv webm avi mov"));
    add(Kind::Config, QStringLiteral("toml yaml yml ini conf cfg"));
    return m;
  }();
  return map.value(s, Kind::File);
}

Kind kindForFile(const QFileInfo &fi) {
  const QString suffix = fi.suffix().toLower();
  static const QStringList programs = {QStringLiteral("sh"), QStringLiteral("bash"), QStringLiteral("zsh"),
                                       QStringLiteral("py"), QStringLiteral("pl"), QStringLiteral("rb"),
                                       QStringLiteral("appimage"), QStringLiteral("run"), QStringLiteral("bin")};
  if ((suffix.isEmpty() || programs.contains(suffix)) && fi.isFile() && fi.isExecutable()) {
    return Kind::Program;
  }
  return kindForSuffix(suffix);
}

// The Dots style (the Nothing look): the icon is drawn small in the Mono style, and every cell it fills becomes a
// round dot, the bigger the more of the cell is covered. The result is cached: the lists paint many icons.
static void paintDots(QPainter *p, Kind kind, const QRect &r) {
  namespace th = mango::theme;
  const qreal dpr = p->device()->devicePixelRatioF();
  const int side = std::min(r.width(), r.height());
  const int n = side <= 18 ? 8 : side <= 26 ? 10 : side <= 40 ? 12 : 16; // cells per side
  static QHash<QString, QPixmap> cache;
  const QString key = QString::number(static_cast<int>(kind)) + QLatin1Char('/') + QString::number(side) + QLatin1Char('/') +
                      QString::number(dpr) + QLatin1Char('/') + th::accent.name() + th::textDim.name();
  auto it = cache.constFind(key);
  if (it == cache.constEnd()) {
    if (cache.size() > 300) {
      cache.clear();
    }
    constexpr int s = 4; // the icon is drawn s times bigger and counted by cells
    QImage hi(n * s, n * s, QImage::Format_ARGB32_Premultiplied);
    hi.fill(Qt::transparent);
    {
      QPainter hp(&hi);
      const th::IconStyle saved = th::iconStyle;
      th::iconStyle = th::IconStyle::Mono;
      paintBuiltin(&hp, kind, QRect(0, 0, n * s, n * s));
      th::iconStyle = saved;
    }
    QPixmap pm(QSize(side, side) * dpr);
    pm.setDevicePixelRatio(dpr);
    pm.fill(Qt::transparent);
    {
      QPainter dp(&pm);
      dp.setRenderHint(QPainter::Antialiasing);
      dp.setPen(Qt::NoPen);
      const double cell = static_cast<double>(side) / n;
      for (int cy = 0; cy < n; ++cy) {
        for (int cx = 0; cx < n; ++cx) {
          double a = 0.0;
          double red = 0.0;
          double green = 0.0;
          double blue = 0.0;
          for (int y = 0; y < s; ++y) {
            for (int x = 0; x < s; ++x) {
              const QRgb px = hi.pixel(cx * s + x, cy * s + y);
              a += qAlpha(px);
              red += qRed(px);
              green += qGreen(px);
              blue += qBlue(px);
            }
          }
          const double cover = a / (255.0 * s * s);
          if (cover < 0.12) {
            continue;
          }
          dp.setBrush(QColor(std::clamp(static_cast<int>(red / a * 255.0), 0, 255),
                             std::clamp(static_cast<int>(green / a * 255.0), 0, 255),
                             std::clamp(static_cast<int>(blue / a * 255.0), 0, 255)));
          const double rad = cell * 0.5 * 0.92 * std::clamp(0.42 + cover * 0.9, 0.0, 1.0);
          dp.drawEllipse(QPointF((cx + 0.5) * cell, (cy + 0.5) * cell), rad, rad);
        }
      }
    }
    it = cache.insert(key, pm);
  }
  p->drawPixmap(QPoint(r.left() + (r.width() - side) / 2, r.top() + (r.height() - side) / 2), it.value());
}

static void paintBuiltin(QPainter *p, Kind kind, const QRect &r) {
  using namespace mango::theme;
  if (iconStyle == IconStyle::Dots) {
    paintDots(p, kind, r);
    return;
  }
  // Mono: every kind of file is drawn in one quiet color (folders and Home keep the accent).
  const bool mono = iconStyle == IconStyle::Mono;
  const QColor kBlue = mono ? textDim : mango::icons::kBlue;
  const QColor kOrange = mono ? textDim : mango::icons::kOrange;
  const QColor kYellow = mono ? textDim : mango::icons::kYellow;
  const QColor kPurple = mono ? textDim : mango::icons::kPurple;
  const QColor kPink = mono ? textDim : mango::icons::kPink;
  const QColor kTeal = mono ? textDim : mango::icons::kTeal;
  const QColor kGreen = mono ? textDim : mango::icons::kGreen;
  p->save();
  p->setRenderHint(QPainter::Antialiasing);
  const QRectF rf = QRectF(r).adjusted(0.5, 0.5, -0.5, -0.5);
  const auto X = [&](double f) { return rf.left() + f * rf.width(); };
  const auto Y = [&](double f) { return rf.top() + f * rf.height(); };
  const auto P = [&](double x, double y) { return QPointF(X(x), Y(y)); };
  const auto R = [&](double x, double y, double w, double h) {
    return QRectF(X(x), Y(y), w * rf.width(), h * rf.height());
  };
  const auto outline = [&](const QColor &c) {
    p->setPen(QPen(c, 1.3, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
    p->setBrush(Qt::NoBrush);
  };
  const auto fill = [&](const QColor &c) {
    p->setPen(Qt::NoPen);
    p->setBrush(c);
  };
  const auto page = [&](const QColor &c) {
    outline(c);
    p->drawPolygon(poly({P(.2, 0), P(.65, 0), P(.85, .2), P(.85, 1), P(.2, 1)}));
    p->drawPolyline(poly({P(.65, 0), P(.65, .2), P(.85, .2)}));
  };
  const auto lines = [&](const QColor &c) {
    outline(c);
    p->drawLine(P(.35, .5), P(.7, .5));
    p->drawLine(P(.35, .7), P(.7, .7));
  };

  switch (kind) {
  case Kind::Folder:
    fill(accent);
    p->drawRoundedRect(R(0, .12, .45, .2), 1.5, 1.5);
    p->drawRoundedRect(R(0, .25, 1, .65), 2.5, 2.5);
    break;
  case Kind::File:
    page(textDim);
    break;
  case Kind::Text:
    page(textDim);
    lines(textDim);
    break;
  case Kind::Documents:
    page(kTeal);
    lines(kTeal);
    break;
  case Kind::Code:
    page(kBlue);
    outline(kBlue);
    p->drawPolyline(poly({P(.46, .42), P(.34, .6), P(.46, .78)}));
    p->drawPolyline(poly({P(.58, .42), P(.7, .6), P(.58, .78)}));
    break;
  case Kind::Image:
  case Kind::Pictures:
    outline(kOrange);
    p->drawRoundedRect(R(0, .12, 1, .76), 2, 2);
    p->drawPolyline(poly({P(.1, .78), P(.4, .5), P(.6, .7), P(.75, .58), P(.92, .78)}));
    fill(kOrange);
    p->drawEllipse(R(.18, .27, .2, .2));
    break;
  case Kind::Archive:
    outline(kYellow);
    p->drawRoundedRect(R(.1, .05, .8, .9), 2, 2);
    p->setPen(QPen(kYellow, 1.3, Qt::DotLine));
    p->drawLine(P(.5, .12), P(.5, .88));
    break;
  case Kind::Audio:
  case Kind::Music:
    outline(kPurple);
    p->drawLine(P(.65, .15), P(.65, .75));
    p->drawLine(P(.65, .15), P(.9, .3));
    fill(kPurple);
    p->drawEllipse(R(.3, .62, .35, .3));
    break;
  case Kind::Video:
  case Kind::Videos:
    outline(kPink);
    p->drawRoundedRect(R(0, .15, 1, .7), 2, 2);
    fill(kPink);
    p->drawPolygon(poly({P(.4, .35), P(.4, .65), P(.66, .5)}));
    break;
  case Kind::Config:
    outline(kTeal);
    p->drawRoundedRect(R(0, .1, 1, .8), 2, 2);
    p->drawLine(P(.2, .35), P(.8, .35));
    p->drawLine(P(.2, .65), P(.8, .65));
    fill(kTeal);
    p->drawEllipse(R(.3, .27, .16, .16));
    p->drawEllipse(R(.55, .57, .16, .16));
    break;
  case Kind::Home:
    outline(accent);
    p->drawPolygon(poly({P(.5, .05), P(1, .5), P(.85, .5), P(.85, .95), P(.15, .95),
                         P(.15, .5), P(0, .5)}));
    break;
  case Kind::Downloads:
    outline(kBlue);
    p->drawLine(P(.5, .05), P(.5, .65));
    p->drawPolyline(poly({P(.25, .45), P(.5, .7), P(.75, .45)}));
    p->drawLine(P(.1, .92), P(.9, .92));
    break;
  case Kind::Root:
    outline(textDim);
    p->drawRoundedRect(R(0, .3, 1, .45), 2, 2);
    fill(textDim);
    p->drawEllipse(R(.74, .46, .1, .12));
    break;
  case Kind::Program: // a small terminal window with a prompt
    outline(kGreen);
    p->drawRoundedRect(R(0, .12, 1, .76), 2, 2);
    p->drawPolyline(poly({P(.22, .36), P(.4, .5), P(.22, .64)}));
    p->drawLine(P(.5, .66), P(.78, .66));
    break;
  case Kind::Trash:
    outline(textDim);
    p->drawLine(P(.1, .2), P(.9, .2));
    p->drawRoundedRect(R(.2, .2, .6, .75), 2, 2);
    p->drawPolyline(poly({P(.38, .2), P(.38, .05), P(.62, .05), P(.62, .2)}));
    break;
  }
  p->restore();
}

namespace {
// The names of the freedesktop icon specification, the first one the theme has wins.
QIcon themedIcon(Kind k) {
  const auto L = [](std::initializer_list<const char *> l) {
    QStringList out;
    for (const char *s : l) {
      out << QString::fromLatin1(s);
    }
    return out;
  };
  QStringList names;
  switch (k) {
  case Kind::Folder: names = L({"folder"}); break;
  case Kind::File: names = L({"text-x-generic", "application-octet-stream"}); break;
  case Kind::Text: names = L({"text-x-generic", "text-plain"}); break;
  case Kind::Code: names = L({"text-x-script", "text-x-source", "text-x-generic"}); break;
  case Kind::Image: names = L({"image-x-generic"}); break;
  case Kind::Archive: names = L({"package-x-generic", "application-x-archive", "application-zip"}); break;
  case Kind::Audio: names = L({"audio-x-generic"}); break;
  case Kind::Video: names = L({"video-x-generic"}); break;
  case Kind::Config: names = L({"preferences-other", "text-x-generic"}); break;
  case Kind::Home: names = L({"user-home", "go-home", "folder-home"}); break;
  case Kind::Documents: names = L({"folder-documents", "folder"}); break;
  case Kind::Downloads: names = L({"folder-download", "folder-downloads", "folder"}); break;
  case Kind::Pictures: names = L({"folder-pictures", "folder"}); break;
  case Kind::Music: names = L({"folder-music", "folder"}); break;
  case Kind::Videos: names = L({"folder-videos", "folder"}); break;
  case Kind::Root: names = L({"drive-harddisk", "computer"}); break;
  case Kind::Trash: names = L({"user-trash", "edit-delete"}); break;
  case Kind::Program: names = L({"application-x-executable", "utilities-terminal"}); break;
  }
  for (const QString &n : names) {
    if (QIcon::hasThemeIcon(n)) {
      return QIcon::fromTheme(n);
    }
  }
  return QIcon();
}
} // namespace

// The icon theme of the system if one is chosen in Settings (and has the icon), otherwise the built-in icons.
void paint(QPainter *p, Kind kind, const QRect &r) {
  const QString id = Settings::instance().text(QStringLiteral("appearance/iconTheme"));
  if (!id.isEmpty()) {
    static QString applied;
    static QHash<int, QIcon> cache;
    if (applied != id) {
      QIcon::setThemeName(id);
      cache.clear();
      applied = id;
    }
    auto it = cache.find(static_cast<int>(kind));
    if (it == cache.end()) {
      it = cache.insert(static_cast<int>(kind), themedIcon(kind));
    }
    if (!it->isNull()) {
      it->paint(p, r);
      return;
    }
  }
  paintBuiltin(p, kind, r);
}

QList<QPair<QString, QString>> systemThemes() {
  QList<QPair<QString, QString>> out;
  QStringList seen;
  for (const QString &base : QIcon::themeSearchPaths()) {
    const QDir dir(base);
    const QStringList names = dir.entryList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name | QDir::IgnoreCase);
    for (const QString &name : names) {
      if (seen.contains(name) || name == QLatin1String("hicolor") || name == QLatin1String("default") ||
          name == QLatin1String("locolor")) {
        continue;
      }
      const QString index = dir.filePath(name + QStringLiteral("/index.theme"));
      if (!QFileInfo::exists(index)) {
        continue;
      }
      const QSettings ini(index, QSettings::IniFormat);
      if (ini.value(QStringLiteral("Icon Theme/Hidden")).toBool() ||
          ini.value(QStringLiteral("Icon Theme/Directories")).toStringList().isEmpty()) {
        continue; // hidden, or a theme of cursors
      }
      seen << name;
      const QString title = ini.value(QStringLiteral("Icon Theme/Name")).toString();
      out.append({name, title.isEmpty() ? name : title});
    }
  }
  std::sort(out.begin(), out.end(), [](const QPair<QString, QString> &a, const QPair<QString, QString> &b) {
    return a.second.compare(b.second, Qt::CaseInsensitive) < 0;
  });
  return out;
}

QPixmap sampleStrip(const QString &token, int size, qreal dpr) {
  namespace th = mango::theme;
  static const Kind kinds[] = {Kind::Folder, Kind::Code, Kind::Image, Kind::Audio, Kind::Archive};
  constexpr int gap = 5;
  constexpr int count = 5;
  const bool system = token.startsWith(QLatin1String("theme:"));
  static QHash<QString, QPixmap> cache; // the strips of the system themes: making one switches the theme for a moment
  const QString cacheKey = token + QLatin1Char('@') + QString::number(size) + QLatin1Char('@') + QString::number(dpr);
  if (system) {
    const auto it = cache.constFind(cacheKey);
    if (it != cache.constEnd()) {
      return it.value();
    }
  }
  QPixmap strip(QSize(count * size + (count - 1) * gap, size) * dpr);
  strip.setDevicePixelRatio(dpr);
  strip.fill(Qt::transparent);
  {
    QPainter p(&strip);
    p.setRenderHint(QPainter::Antialiasing);
    if (system) {
      const QString saved = QIcon::themeName();
      QIcon::setThemeName(token.mid(6));
      int x = 0;
      for (const Kind k : kinds) {
        const QIcon ic = themedIcon(k);
        const QRect r(x, 0, size, size);
        if (ic.isNull()) {
          paintBuiltin(&p, k, r);
        } else {
          ic.paint(&p, r);
        }
        x += size + gap;
      }
      QIcon::setThemeName(saved);
    } else {
      const th::IconStyle saved = th::iconStyle;
      const QString v = token.mid(6);
      const QString themeIcons = th::prop(QStringLiteral("icons.style")).toLower();
      const th::IconStyle themeStyle = themeIcons == QLatin1String("mono")   ? th::IconStyle::Mono
                                       : themeIcons == QLatin1String("dots") ? th::IconStyle::Dots
                                                                             : th::IconStyle::Color;
      th::iconStyle = v == QLatin1String("mono")    ? th::IconStyle::Mono
                      : v == QLatin1String("color") ? th::IconStyle::Color
                      : v == QLatin1String("dots")  ? th::IconStyle::Dots
                                                    : themeStyle;
      int x = 0;
      for (const Kind k : kinds) {
        paintBuiltin(&p, k, QRect(x, 0, size, size));
        x += size + gap;
      }
      th::iconStyle = saved;
    }
  }
  if (system) {
    cache.insert(cacheKey, strip);
  }
  return strip;
}
} // namespace mango::icons