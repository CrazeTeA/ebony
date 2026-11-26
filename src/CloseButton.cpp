#include "CloseButton.hpp"
#include "Theme.hpp"
#include <QEnterEvent>
#include <QPainter>
#include <algorithm>

namespace mango::ui {
void paintCloseMark(QPainter *p, const QRectF &r, const QColor &color) {
  p->save();
  p->setRenderHint(QPainter::Antialiasing);
  const QString fallback = mango::theme::prop(QStringLiteral("progress.shape")).toLower() == QLatin1String("dots")
                               ? QStringLiteral("dots")
                               : QStringLiteral("cross");
  if (mango::theme::prop(QStringLiteral("close.style"), fallback).toLower() == QLatin1String("dots")) {
    p->setPen(Qt::NoPen);
    p->setBrush(color);
    constexpr int kDots = 5; // dots on each diagonal
    const qreal rad = std::max<qreal>(1.0, std::min(r.width(), r.height()) / 9.0);
    for (int i = 0; i < kDots; ++i) {
      const qreal t = static_cast<qreal>(i) / (kDots - 1);
      p->drawEllipse(QPointF(r.left() + t * r.width(), r.top() + t * r.height()), rad, rad);
      p->drawEllipse(QPointF(r.left() + t * r.width(), r.bottom() - t * r.height()), rad, rad);
    }
  } else {
    QPen pen(color, 1.7);
    pen.setCapStyle(Qt::RoundCap);
    p->setPen(pen);
    p->drawLine(r.topLeft(), r.bottomRight());
    p->drawLine(r.topRight(), r.bottomLeft());
  }
  p->restore();
}
} // namespace mango::ui

CloseButton::CloseButton(QWidget *parent) : QAbstractButton(parent) {
  setCursor(Qt::PointingHandCursor);
  setStyleSheet(QStringLiteral("background:transparent;")); // the global QSS would paint a solid background
}

void CloseButton::enterEvent(QEnterEvent *) { update(); }
void CloseButton::leaveEvent(QEvent *) { update(); }

void CloseButton::paintEvent(QPaintEvent *) {
  QPainter p(this);
  const bool hot = underMouse() || isDown();
  // Qualified names: QAbstractButton has its own text(), which would hide the theme color.
  const QColor col = hot ? mango::theme::accent : mango::theme::text;
  const qreal m = std::min(width(), height()) * 0.32;
  mango::ui::paintCloseMark(&p, QRectF(rect()).adjusted(m, m, -m, -m), col);
}