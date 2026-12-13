#include "Icons.hpp"
#include "Theme.hpp"
#include <QHash>
#include <QPainter>
#include <QPolygonF>
#include <QStringList>

namespace mango::icons {
namespace {
const QColor kBlue{0x7A, 0xA2, 0xF7};
const QColor kOrange{0xE0, 0xAF, 0x68};
const QColor kYellow{0xE5, 0xC0, 0x7B};
const QColor kPurple{0xBB, 0x9A, 0xF7};
const QColor kPink{0xF7, 0x76, 0x8E};
const QColor kTeal{0x7D, 0xCF, 0xFF};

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

void paint(QPainter *p, Kind kind, const QRect &r) {
  using namespace mango::theme;
  // Mono: every kind of file is drawn in one quiet color (folders and Home keep the accent).
  const bool mono = iconStyle == IconStyle::Mono;
  const QColor kBlue = mono ? textDim : mango::icons::kBlue;
  const QColor kOrange = mono ? textDim : mango::icons::kOrange;
  const QColor kYellow = mono ? textDim : mango::icons::kYellow;
  const QColor kPurple = mono ? textDim : mango::icons::kPurple;
  const QColor kPink = mono ? textDim : mango::icons::kPink;
  const QColor kTeal = mono ? textDim : mango::icons::kTeal;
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
  case Kind::Trash:
    outline(textDim);
    p->drawLine(P(.1, .2), P(.9, .2));
    p->drawRoundedRect(R(.2, .2, .6, .75), 2, 2);
    p->drawPolyline(poly({P(.38, .2), P(.38, .05), P(.62, .05), P(.62, .2)}));
    break;
  }
  p->restore();
}
} // namespace mango::icons