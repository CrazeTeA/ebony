#pragma once
#include "Settings.hpp"
#include <QEasingCurve>
#include <QGraphicsOpacityEffect>
#include <QPointer>
#include <QVariantAnimation>
#include <QWidget>
#include <algorithm>
#include <functional>

// Appearance animations of the cards that float over the window. Everything is switched by the options of
// the "Animation" page of the Settings card: the master switch, the speed and the style of the cards.
namespace mango::anim {
inline bool enabled() { return Settings::instance().flag(QStringLiteral("anim/enabled")); }
inline bool cards() { return enabled() && Settings::instance().flag(QStringLiteral("anim/cards")); }
inline bool zen() { return enabled() && Settings::instance().flag(QStringLiteral("anim/zen")); }

// A time in ms multiplied by the speed option.
inline int scaled(int ms) {
  const QString s = Settings::instance().text(QStringLiteral("anim/speed"));
  const double k = s == QLatin1String("fast") ? 0.6 : (s == QLatin1String("slow") ? 1.8 : 1.0);
  return std::max(1, static_cast<int>(ms * k));
}

inline bool slideStyle() {
  return Settings::instance().text(QStringLiteral("anim/cardStyle")) == QLatin1String("slide");
}

// Stops the running fade of the card and gives it its normal look back. Cards that are shown again and again
// (the banner, the command palette) call it before they show.
inline void cancel(QWidget *w) {
  const auto running = w->findChildren<QVariantAnimation *>(QString(), Qt::FindDirectChildrenOnly);
  for (QVariantAnimation *x : running) {
    x->stop();
  }
  w->setGraphicsEffect(nullptr);
  w->setProperty("animFading", false);
}

// The card fades in (and rises a little). Call it right after show() and raise().
inline void appear(QWidget *w) {
  if (!cards()) {
    return;
  }
  auto *fx = new QGraphicsOpacityEffect(w);
  fx->setOpacity(0.0);
  w->setGraphicsEffect(fx);
  const QPoint end = w->pos();
  const bool slide = slideStyle();
  auto *a = new QVariantAnimation(w);
  a->setStartValue(0.0);
  a->setEndValue(1.0);
  a->setDuration(scaled(200));
  a->setEasingCurve(QEasingCurve::OutCubic);
  const QPointer<QGraphicsOpacityEffect> guard(fx);
  QObject::connect(a, &QVariantAnimation::valueChanged, w, [w, guard, end, slide](const QVariant &v) {
    const double t = v.toDouble();
    if (guard) {
      guard->setOpacity(t);
    }
    if (slide) {
      w->move(end.x(), end.y() + static_cast<int>((1.0 - t) * 16.0));
    }
  });
  QObject::connect(a, &QAbstractAnimation::finished, w, [w] { w->setGraphicsEffect(nullptr); });
  a->start(QAbstractAnimation::DeleteWhenStopped);
}

// The card fades out, then done() is called (hide it and delete it there). A second call while the card
// is already fading out does nothing.
inline void disappear(QWidget *w, std::function<void()> done) {
  if (!cards() || !w->isVisible()) {
    done();
    return;
  }
  if (w->property("animFading").toBool()) {
    return;
  }
  const auto running = w->findChildren<QVariantAnimation *>(QString(), Qt::FindDirectChildrenOnly);
  for (QVariantAnimation *x : running) {
    x->stop(); // an unfinished fade-in must not touch the new effect
  }
  w->setProperty("animFading", true);
  auto *fx = new QGraphicsOpacityEffect(w);
  fx->setOpacity(1.0);
  w->setGraphicsEffect(fx);
  const QPoint start = w->pos();
  const bool slide = slideStyle();
  auto *a = new QVariantAnimation(w);
  a->setStartValue(1.0);
  a->setEndValue(0.0);
  a->setDuration(scaled(140));
  a->setEasingCurve(QEasingCurve::InCubic);
  const QPointer<QGraphicsOpacityEffect> guard(fx);
  QObject::connect(a, &QVariantAnimation::valueChanged, w, [w, guard, start, slide](const QVariant &v) {
    const double t = v.toDouble();
    if (guard) {
      guard->setOpacity(t);
    }
    if (slide) {
      w->move(start.x(), start.y() + static_cast<int>((1.0 - t) * 12.0));
    }
  });
  QObject::connect(a, &QAbstractAnimation::finished, w, [w, done = std::move(done)] {
    w->setProperty("animFading", false);
    done();
  });
  a->start(QAbstractAnimation::DeleteWhenStopped);
}
} // namespace mango::anim
