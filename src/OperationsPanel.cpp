#include "OperationsPanel.hpp"
#include "Theme.hpp"
#include <QCoreApplication>
#include <QAbstractButton>
#include <QCheckBox>
#include <QEasingCurve>
#include <QFontMetrics>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QLabel>
#include <QLinearGradient>
#include <QLocale>
#include <QPainter>
#include <QPainterPath>
#include <QPropertyAnimation>
#include <QPushButton>
#include <QSet>
#include <QTimer>
#include <QVBoxLayout>
#include <QVariantAnimation>
#include <algorithm>

namespace {
const QColor kAmber(0xE5, 0xC0, 0x7B);
const QColor kRed(0xE0, 0x6C, 0x75);

QString fmtEta(qint64 s) {
  if (s < 0) {
    return QStringLiteral("—");
  }
  const qint64 h = s / 3600;
  const qint64 m = (s % 3600) / 60;
  const qint64 sec = s % 60;
  if (h > 0) {
    return QStringLiteral("%1:%2:%3").arg(h).arg(m, 2, 10, QLatin1Char('0')).arg(sec, 2, 10, QLatin1Char('0'));
  }
  return QStringLiteral("%1:%2").arg(m).arg(sec, 2, 10, QLatin1Char('0'));
}

// Текст в одну строку, который сам сокращается под доступную ширину и не распирает панель.
class ElidedText : public QWidget {
public:
  explicit ElidedText(QWidget *parent = nullptr) : QWidget(parent) {
    setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
  }
  void setText(const QString &t) {
    if (t == text_) {
      return;
    }
    text_ = t;
    setToolTip(t);
    update();
  }
  void setColor(const QColor &c) {
    if (c == color_) {
      return;
    }
    color_ = c;
    update();
  }
  void setBold(bool b) {
    QFont f = font();
    f.setBold(b);
    setFont(f);
    updateGeometry();
  }
  void setAlign(Qt::Alignment a) {
    align_ = a;
    update();
  }
  QSize sizeHint() const override { return {0, fontMetrics().height() + 2}; }
  QSize minimumSizeHint() const override { return {0, fontMetrics().height() + 2}; }

protected:
  void paintEvent(QPaintEvent *) override {
    QPainter p(this);
    p.setPen(color_);
    p.drawText(rect(), static_cast<int>(align_ | Qt::AlignVCenter),
               fontMetrics().elidedText(text_, Qt::ElideMiddle, width()));
  }

private:
  QString text_;
  QColor color_ = mango::theme::text;
  Qt::Alignment align_ = Qt::AlignLeft;
};

// Толстая скруглённая полоса: градиент, плавное догоняние значения, блик при работе,
// бегущий маркер при подготовке. Тема может заменить её рядом точек ([widget.progress] shape = dots).
// Блик и маркер крутятся, только пока виджет виден.
class FancyBar : public QWidget {
public:
  enum class Mode { Normal, Paused, Error, Indeterminate };

  explicit FancyBar(QWidget *parent = nullptr) : QWidget(parent) {
    setFixedHeight(10);
    grow_ = new QVariantAnimation(this);
    grow_->setDuration(220); // чуть больше интервала обновлений: движение без рывков
    grow_->setEasingCurve(QEasingCurve::Linear);
    connect(grow_, &QVariantAnimation::valueChanged, this, [this](const QVariant &v) {
      shown_ = v.toDouble();
      update();
    });
    shimmer_ = new QVariantAnimation(this);
    shimmer_->setStartValue(0.0);
    shimmer_->setEndValue(1.0);
    shimmer_->setDuration(1500);
    shimmer_->setLoopCount(-1);
    connect(shimmer_, &QVariantAnimation::valueChanged, this, [this](const QVariant &v) {
      phase_ = v.toDouble();
      update();
    });
  }

  void setProgress(double v) {
    const double t = std::clamp(v, 0.0, 1.0);
    if (qFuzzyCompare(t + 1.0, target_ + 1.0)) {
      return;
    }
    target_ = t;
    grow_->stop();
    grow_->setStartValue(shown_);
    grow_->setEndValue(target_);
    grow_->start();
  }

  void setMode(Mode m) {
    if (mode_ == m) {
      return;
    }
    mode_ = m;
    syncShimmer();
    update();
  }

  // Вызывается при каждом обновлении строки: тема могла сменить стиль полосы.
  void refreshStyle() { syncShimmer(); }

protected:
  void showEvent(QShowEvent *) override { syncShimmer(); }
  void hideEvent(QHideEvent *) override { shimmer_->stop(); }

  void paintEvent(QPaintEvent *) override {
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    if (dots()) {
      paintDots(p);
      return;
    }
    const QRectF r = QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5);
    const qreal rad = r.height() / 2.0;
    QPainterPath track;
    track.addRoundedRect(r, rad, rad);
    p.fillPath(track, QColor(0, 0, 0, 90));
    p.setClipPath(track);

    const QColor base = barColor();
    const auto pill = [&](const QRectF &seg) {
      QLinearGradient g(seg.topLeft(), seg.topRight());
      g.setColorAt(0.0, base.darker(120));
      g.setColorAt(1.0, base.lighter(115));
      p.setPen(Qt::NoPen);
      p.setBrush(g);
      p.drawRoundedRect(seg, rad, rad);
    };

    if (mode_ == Mode::Indeterminate) {
      const qreal w = r.width() * 0.3;
      pill(QRectF(r.left() - w + phase_ * (r.width() + w), r.top(), w, r.height()));
      return;
    }
    if (shown_ <= 0.0) {
      return;
    }
    const qreal w = std::max(r.height(), r.width() * shown_);
    const QRectF seg(r.left(), r.top(), w, r.height());
    pill(seg);
    if (mode_ == Mode::Normal) {
      QPainterPath segPath;
      segPath.addRoundedRect(seg, rad, rad);
      p.setClipPath(segPath, Qt::IntersectClip);
      const qreal bw = std::max(60.0, w * 0.25);
      const qreal x = seg.left() - bw + phase_ * (seg.width() + bw);
      QLinearGradient sg(x, 0, x + bw, 0);
      sg.setColorAt(0.0, QColor(255, 255, 255, 0));
      sg.setColorAt(0.5, QColor(255, 255, 255, 70));
      sg.setColorAt(1.0, QColor(255, 255, 255, 0));
      p.fillRect(QRectF(x, r.top(), bw, r.height()), sg);
    }
  }

private:
  static bool dots() { return mango::theme::progressStyle == mango::theme::ProgressStyle::Dots; }

  // Ряд точек: заполненные — цветом полосы, пустые — приглушённые. Неполная точка — полупрозрачная.
  // При подготовке по ряду бежит светлая «голова» с затухающим хвостом.
  void paintDots(QPainter &p) {
    using namespace mango::theme;
    const int d = std::clamp(propInt(QStringLiteral("progress.dotSize"), 4), 2, 10);
    const int gap = std::clamp(propInt(QStringLiteral("progress.dotGap"), 3), 1, 12);
    const int n = std::max(1, (width() + gap) / (d + gap));
    const qreal span = static_cast<qreal>(n) * d + static_cast<qreal>(n - 1) * gap;
    const qreal x0 = (width() - span) / 2.0;
    const qreal y = (height() - d) / 2.0;
    QColor off = textDim;
    off.setAlpha(60);
    const QColor on = barColor();
    const qreal head = phase_ * 1.25; // голова уходит за край, и хвост успевает «вытечь»
    const qreal fill = shown_ * n;
    p.setPen(Qt::NoPen);
    for (int k = 0; k < n; ++k) {
      QColor c = off;
      if (mode_ == Mode::Indeterminate) {
        const qreal dist = head - (k + 0.5) / n;
        if (dist >= 0.0 && dist < 0.25) {
          c = on;
          c.setAlpha(60 + static_cast<int>(195.0 * (1.0 - dist / 0.25)));
        }
      } else {
        const qreal f = std::clamp(fill - k, 0.0, 1.0);
        if (f >= 1.0) {
          c = on;
        } else if (f > 0.0) {
          c = on;
          c.setAlpha(60 + static_cast<int>(195.0 * f));
        }
      }
      p.setBrush(c);
      p.drawEllipse(QRectF(x0 + k * (d + gap), y, d, d));
    }
  }

  QColor barColor() const {
    switch (mode_) {
    case Mode::Paused: return kAmber;
    case Mode::Error: return kRed;
    default: return mango::theme::accent;
    }
  }

  void syncShimmer() {
    // Блик нужен только плавной полосе; точкам достаточно бегущей головы при подготовке.
    const bool want = isVisible() && (mode_ == Mode::Indeterminate || (mode_ == Mode::Normal && !dots()));
    if (want && shimmer_->state() != QAbstractAnimation::Running) {
      shimmer_->start();
    } else if (!want) {
      shimmer_->stop();
    }
  }

  QVariantAnimation *grow_;
  QVariantAnimation *shimmer_;
  double shown_ = 0.0;
  double target_ = 0.0;
  double phase_ = 0.0;
  Mode mode_ = Mode::Normal;
};

// Круглая кнопка с иконкой, нарисованной кодом (не зависит от шрифтов).
class IconButton : public QAbstractButton {
public:
  enum class Icon { Pause, Play, Cancel };

  explicit IconButton(QWidget *parent = nullptr) : QAbstractButton(parent) {
    setFixedSize(28, 28);
    setFocusPolicy(Qt::NoFocus); // фокус остаётся в списке файлов
    setCursor(Qt::PointingHandCursor);
    setAttribute(Qt::WA_Hover);
  }
  void setIconKind(Icon i) {
    if (icon_ != i) {
      icon_ = i;
      update();
    }
  }

protected:
  void paintEvent(QPaintEvent *) override {
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    const bool hot = underMouse();
    const bool danger = icon_ == Icon::Cancel;
    const QRectF r = QRectF(rect()).adjusted(2, 2, -2, -2);
    if (hot || isDown()) {
      QColor tint = danger ? kRed : QColor(255, 255, 255);
      tint.setAlpha(isDown() ? 70 : (danger ? 46 : 26));
      p.setPen(Qt::NoPen);
      p.setBrush(tint);
      p.drawEllipse(r);
    }
    const QColor fg = hot ? (danger ? kRed : mango::theme::text) : mango::theme::textDim;
    const QPointF c = r.center();
    switch (icon_) {
    case Icon::Pause:
      p.setPen(Qt::NoPen);
      p.setBrush(fg);
      p.drawRoundedRect(QRectF(c.x() - 5.0, c.y() - 5.0, 3.2, 10.0), 1.0, 1.0);
      p.drawRoundedRect(QRectF(c.x() + 1.8, c.y() - 5.0, 3.2, 10.0), 1.0, 1.0);
      break;
    case Icon::Play: {
      p.setPen(Qt::NoPen);
      p.setBrush(fg);
      const QPointF tri[3] = {QPointF(c.x() - 3.5, c.y() - 5.5), QPointF(c.x() - 3.5, c.y() + 5.5),
                              QPointF(c.x() + 5.5, c.y())};
      p.drawPolygon(tri, 3);
      break;
    }
    case Icon::Cancel:
      p.setPen(QPen(fg, 1.8, Qt::SolidLine, Qt::RoundCap));
      p.drawLine(QPointF(c.x() - 4.0, c.y() - 4.0), QPointF(c.x() + 4.0, c.y() + 4.0));
      p.drawLine(QPointF(c.x() + 4.0, c.y() - 4.0), QPointF(c.x() - 4.0, c.y() + 4.0));
      break;
    }
  }

private:
  Icon icon_ = Icon::Pause;
};

// Вопрос «файл уже существует»: что за файл, чем отличаются старый и новый, три варианта ответа
// и «применить ко всем». Показывается внутри строки операции, пока рабочий поток ждёт ответа.
class ConflictBox : public QWidget {
  Q_DECLARE_TR_FUNCTIONS(ConflictBox)
public:
  using Answer = OperationQueue::Answer;

  ConflictBox(OperationQueue *q, QWidget *parent) : QWidget(parent), q_(q) {
    setStyleSheet(QStringLiteral("background:transparent;"));
    head_ = new ElidedText;
    head_->setBold(true);
    existing_ = new ElidedText;
    incoming_ = new ElidedText;
    replace_ = new QPushButton(tr("Replace"));
    skip_ = new QPushButton(tr("Skip"));
    both_ = new QPushButton(tr("Keep both"));
    all_ = new QCheckBox(tr("Apply to all"));
    for (QAbstractButton *b : {static_cast<QAbstractButton *>(replace_), static_cast<QAbstractButton *>(skip_),
                               static_cast<QAbstractButton *>(both_), static_cast<QAbstractButton *>(all_)}) {
      b->setFocusPolicy(Qt::NoFocus); // фокус остаётся в списке файлов
      b->setCursor(Qt::PointingHandCursor);
    }
    replace_->setToolTip(tr("Overwrite the existing file with the new one"));
    skip_->setToolTip(tr("Leave the existing file untouched"));
    both_->setToolTip(tr("Keep the existing file and save the new one as name_copy"));

    auto *headRow = new QHBoxLayout;
    headRow->setSpacing(8);
    headRow->addWidget(head_, 1);
    headRow->addWidget(all_);
    auto *buttons = new QHBoxLayout;
    buttons->setSpacing(8);
    buttons->addWidget(replace_);
    buttons->addWidget(skip_);
    buttons->addWidget(both_);
    buttons->addStretch(1);
    auto *l = new QVBoxLayout(this);
    l->setContentsMargins(0, 4, 0, 0);
    l->setSpacing(4);
    l->addLayout(headRow);
    l->addWidget(existing_);
    l->addWidget(incoming_);
    l->addLayout(buttons);

    connect(replace_, &QAbstractButton::clicked, this, [this] { answer(Answer::Replace); });
    connect(skip_, &QAbstractButton::clicked, this, [this] { answer(Answer::Skip); });
    connect(both_, &QAbstractButton::clicked, this, [this] { answer(Answer::KeepBoth); });
  }

  void setConflict(int jobId, const OperationQueue::Conflict &c) {
    using namespace mango::theme;
    jobId_ = jobId;
    if (key_ != c.dstPath) { // новый вопрос: галочку не переносим
      key_ = c.dstPath;
      all_->setChecked(false);
    }
    head_->setText(tr("\"%1\" already exists").arg(c.name));
    head_->setColor(text);
    existing_->setColor(textDim);
    incoming_->setColor(textDim);
    QString tag;
    if (c.srcTime.isValid() && c.dstTime.isValid()) {
      if (c.srcTime > c.dstTime) {
        tag = tr(" · newer");
      } else if (c.srcTime < c.dstTime) {
        tag = tr(" · older");
      }
    }
    const auto when = [](const QDateTime &t) {
      return t.isValid() ? QLocale().toString(t, QLocale::ShortFormat) : QStringLiteral("—");
    };
    existing_->setText(tr("Existing: %1 · %2").arg(mango::format::size(c.dstSize), when(c.dstTime)));
    incoming_->setText(tr("New: %1 · %2%3").arg(mango::format::size(c.srcSize), when(c.srcTime), tag));

    replace_->setStyleSheet(buttonStyle(false));
    skip_->setStyleSheet(buttonStyle(false));
    both_->setStyleSheet(buttonStyle(true)); // безопасный вариант выделен
    all_->setStyleSheet(
        QStringLiteral("QCheckBox{color:%1;background:transparent;spacing:6px;}"
                       "QCheckBox::indicator{width:14px;height:14px;border:1px solid %2;border-radius:3px;"
                       "background:transparent;}"
                       "QCheckBox::indicator:checked{background:%3;border-color:%3;}")
            .arg(text.name(), border.name(), accent.name()));
  }

private:
  static QString buttonStyle(bool primary) {
    using namespace mango::theme;
    return QStringLiteral("QPushButton{background:%1;color:%2;border:1px solid %3;border-radius:%4px;"
                          "padding:3px 12px;}"
                          "QPushButton:hover{border-color:%5;}")
        .arg(primary ? accent.name() : surface.name(), primary ? bg.name() : text.name(),
             primary ? accent.name() : border.name())
        .arg(metrics::radiusSmall)
        .arg(accent.name());
  }

  void answer(Answer a) { q_->resolveConflict(jobId_, a, all_->isChecked()); }

  OperationQueue *q_;
  int jobId_ = -1;
  QString key_;
  ElidedText *head_;
  ElidedText *existing_;
  ElidedText *incoming_;
  QPushButton *replace_;
  QPushButton *skip_;
  QPushButton *both_;
  QCheckBox *all_;
};

} // namespace

// Одна строка = одна операция: заголовок, процент, кнопки, полоса, статистика
// и (если нужно) вопрос о конфликте. Используется и в основной панели, и в окошке очереди.
// Без Q_OBJECT: кнопки — лямбды.
class OpRow : public QWidget {
  Q_DECLARE_TR_FUNCTIONS(OpRow)
public:
  OpRow(OperationQueue *q, QWidget *parent) : QWidget(parent), q_(q) {
    using namespace mango::theme;
    // Глобальный QSS красит фон всем QWidget (в т.ч. нашим подклассам без Q_OBJECT):
    // внутри скруглённой карточки это давало тёмную плашку с острыми углами.
    setStyleSheet(QStringLiteral("background:transparent;"));

    title_ = new ElidedText;
    title_->setBold(true);
    title_->setColor(text);

    pct_ = new QLabel;
    pct_->setAlignment(Qt::AlignRight | Qt::AlignVCenter);

    bar_ = new FancyBar;
    stats_ = new QLabel;
    stats_->setTextFormat(Qt::RichText);
    stats_->setSizePolicy(QSizePolicy::Minimum, QSizePolicy::Preferred);

    cur_ = new ElidedText;
    cur_->setColor(textDim);
    cur_->setAlign(Qt::AlignRight);

    conflict_ = new ConflictBox(q_, this);
    conflict_->hide();

    pause_ = new IconButton;
    cancel_ = new IconButton;
    cancel_->setIconKind(IconButton::Icon::Cancel);
    connect(pause_, &QAbstractButton::clicked, this, [this] {
      if (paused_) {
        q_->resume(id_);
      } else {
        q_->pause(id_);
      }
    });
    connect(cancel_, &QAbstractButton::clicked, this, [this] {
      if (finished_) {
        q_->dismiss(id_);
      } else {
        q_->cancel(id_);
      }
    });

    top_ = new QHBoxLayout;
    top_->setSpacing(8);
    top_->addWidget(title_, 1);
    top_->addWidget(pct_);
    top_->addWidget(pause_);
    top_->addWidget(cancel_);

    auto *bottom = new QHBoxLayout;
    bottom->setSpacing(12);
    bottom->addWidget(stats_, 0);
    bottom->addWidget(cur_, 1);

    auto *l = new QVBoxLayout(this);
    l->setContentsMargins(0, 2, 0, 2);
    l->setSpacing(7);
    l->addLayout(top_);
    l->addWidget(bar_);
    l->addLayout(bottom);
    l->addWidget(conflict_);
    applyPctStyle();
  }

  QHBoxLayout *topLayout() const { return top_; }

  void update(const OperationQueue::JobInfo &i) {
    using S = OperationQueue::State;
    using namespace mango::theme;
    id_ = i.id;
    paused_ = i.state == S::Paused;
    finished_ = i.finished();
    const bool asking = i.conflict.active;
    title_->setText(i.title);
    title_->setColor(text);
    cur_->setColor(textDim);
    applyPctStyle();

    FancyBar::Mode mode = FancyBar::Mode::Normal;
    switch (i.state) {
    case S::Scanning: mode = FancyBar::Mode::Indeterminate; break;
    case S::Paused:
    case S::Cancelled: mode = FancyBar::Mode::Paused; break;
    case S::Failed: mode = FancyBar::Mode::Error; break;
    default: break;
    }
    if (asking) {
      mode = FancyBar::Mode::Paused; // жёлтая полоса: операция ждёт ответа
    }
    double frac = i.total > 0 ? static_cast<double>(i.done) / static_cast<double>(i.total) : 0.0;
    if (i.state == S::Done) {
      frac = 1.0;
    }
    bar_->setMode(mode);
    bar_->setProgress(frac);
    bar_->refreshStyle();

    const bool showPct = i.state == S::Running || i.state == S::Paused || i.state == S::Done;
    pct_->setVisible(showPct);
    pct_->setText(QString::number(qRound(frac * 100.0)) + QLatin1Char('%'));

    pause_->setVisible(!finished_);
    pause_->setIconKind(paused_ ? IconButton::Icon::Play : IconButton::Icon::Pause);
    pause_->setToolTip(paused_ ? tr("Resume") : tr("Pause"));
    cancel_->setToolTip(finished_ ? tr("Close") : tr("Cancel"));

    const auto span = [](const QColor &c, const QString &s) {
      return QStringLiteral("<span style=\"color:%1\">%2</span>").arg(c.name(), s.toHtmlEscaped());
    };
    const auto val = [&span](const QString &s) { return span(mango::theme::text, s); };
    const auto dim = [&span](const QString &s) { return span(mango::theme::textDim, s); };
    const QString sep = dim(QStringLiteral(" · "));

    QString html;
    switch (i.state) {
    case S::Queued: html = dim(tr("Queued")); break;
    case S::Scanning: html = dim(tr("Preparing…")); break;
    case S::Done: html = val(tr("Done")); break;
    case S::Cancelled: html = dim(tr("Cancelled")); break;
    case S::Failed: html = span(kRed, tr("Errors: %1 · %2").arg(i.errors).arg(i.firstError)); break;
    case S::Running:
    case S::Paused:
      if (asking) {
        html = dim(tr("Waiting for your choice"));
      } else if (i.isBytes()) {
        html = val(mango::format::size(i.done)) + dim(QStringLiteral(" / ") + mango::format::size(i.total)) + sep +
               val(mango::format::size(static_cast<qint64>(i.speed)) + tr("/s")) + sep + val(fmtEta(i.etaSec)) +
               dim(tr(" left"));
      } else {
        html = val(QString::number(i.done)) + dim(QStringLiteral(" / ") + QString::number(i.total));
      }
      if (paused_) {
        html = dim(tr("Paused")) + sep + html;
      }
      break;
    }
    stats_->setText(html);

    // Имя текущего файла нужно, только если его нет в заголовке (операция над несколькими объектами).
    const bool working = i.state == S::Running || i.state == S::Paused;
    const bool showCur = working && !asking && !i.current.isEmpty() && !i.title.contains(i.current);
    cur_->setVisible(showCur);
    if (showCur) {
      cur_->setText(i.current);
    }

    conflict_->setVisible(asking);
    if (asking) {
      conflict_->setConflict(i.id, i.conflict);
    }
  }

private:
  // Проценты — крупным шрифтом темы (display), цвет акцента. Перечитывается при каждом обновлении.
  void applyPctStyle() {
    using namespace mango::theme;
    const QFont base = QGuiApplication::font();
    QFont pf = displayFont(base);
    pf.setBold(true);
    if (base.pixelSize() > 0) {
      pf.setPixelSize(qRound(base.pixelSize() * 1.2));
    } else if (base.pointSizeF() > 0) {
      pf.setPointSizeF(base.pointSizeF() * 1.2);
    }
    if (pct_->font() != pf) {
      pct_->setFont(pf);
      pct_->setMinimumWidth(QFontMetrics(pf).horizontalAdvance(QStringLiteral("100%")) + 2);
    }
    const QString css = QStringLiteral("color:%1;").arg(accent.name());
    if (css != pctCss_) {
      pctCss_ = css;
      pct_->setStyleSheet(css);
    }
  }

  OperationQueue *q_;
  int id_ = -1;
  ElidedText *title_;
  QLabel *pct_;
  FancyBar *bar_;
  QLabel *stats_;
  ElidedText *cur_;
  ConflictBox *conflict_;
  IconButton *pause_;
  IconButton *cancel_;
  QHBoxLayout *top_;
  QString pctCss_;
  bool paused_ = false;
  bool finished_ = false;
};

// ---------- OperationsPanel ----------

OperationsPanel::OperationsPanel(OperationQueue *queue, QWidget *parent) : QFrame(parent), queue_(queue) {
  using namespace mango::theme;
  setObjectName(QStringLiteral("Overlay")); // карточка из темы: elevated + рамка + скругление
  auto *l = new QVBoxLayout(this);
  l->setContentsMargins(14, 10, 14, 10);

  main_ = new OpRow(queue_, this);
  l->addWidget(main_);

  badge_ = new QPushButton;
  badge_->setFocusPolicy(Qt::NoFocus);
  badge_->setCursor(Qt::PointingHandCursor);
  badge_->setStyleSheet(QStringLiteral("QPushButton{background:rgba(%1,%2,%3,40);color:%4;border:none;"
                                       "border-radius:10px;padding:2px 10px;}"
                                       "QPushButton:hover{background:rgba(%1,%2,%3,70);}")
                            .arg(accent.red())
                            .arg(accent.green())
                            .arg(accent.blue())
                            .arg(accent.name()));
  badge_->hide();
  badge_->installEventFilter(this); // наведение открывает окошко очереди
  main_->topLayout()->insertWidget(1, badge_); // между заголовком и процентом

  hideTimer_ = new QTimer(this);
  hideTimer_->setSingleShot(true);
  hideTimer_->setInterval(250); // время, чтобы перевести курсор с кнопки на окошко
  connect(hideTimer_, &QTimer::timeout, this, [this] {
    if (popup_ != nullptr) {
      popup_->hide();
    }
  });

  // Теперь есть кому показать вопрос «файл уже существует»: очередь может спрашивать.
  queue_->setInteractive(true);
  connect(queue_, &OperationQueue::changed, this, &OperationsPanel::sync);
  // Успешные и отменённые задачи исчезают сразу; с ошибками остаются до «Закрыть».
  connect(queue_, &OperationQueue::jobFinished, this, [this](const OperationQueue::JobInfo &info, const QString &) {
    if (info.state != OperationQueue::State::Failed || info.passwordNeeded) {
      queue_->dismiss(info.id);
    }
  });
  hide();
}

void OperationsPanel::sync() {
  const QList<OperationQueue::JobInfo> infos = queue_->jobs();
  const bool wasHidden = isHidden();
  setVisible(!infos.isEmpty());
  if (infos.isEmpty()) {
    if (popup_ != nullptr) {
      popup_->hide();
    }
    return;
  }
  // Текущая = первая незавершённая; если все завершены (остались ошибки) — первая из них.
  const OperationQueue::JobInfo *cur = &infos.first();
  for (const OperationQueue::JobInfo &i : infos) {
    if (!i.finished()) {
      cur = &i;
      break;
    }
  }
  main_->update(*cur);
  badge_->setVisible(infos.size() > 1);
  badge_->setText(tr("Queue · %1").arg(infos.size()));
  if (wasHidden && window()->isVisible()) {
    animateIn();
  }
  if (popup_ != nullptr && popup_->isVisible()) {
    syncRows(infos);
    reposition();
  }
}

// Плавное появление: панель «вырастает» по высоте, а не выскакивает рывком.
void OperationsPanel::animateIn() {
  const int h = sizeHint().height();
  auto *a = new QPropertyAnimation(this, "maximumHeight", this);
  a->setStartValue(0);
  a->setEndValue(h);
  a->setDuration(220);
  a->setEasingCurve(QEasingCurve::OutCubic);
  connect(a, &QPropertyAnimation::finished, this, [this] { setMaximumHeight(QWIDGETSIZE_MAX); });
  a->start(QAbstractAnimation::DeleteWhenStopped);
}

void OperationsPanel::ensurePopup() {
  if (popup_ != nullptr) {
    return;
  }
  popup_ = new QFrame(window()); // дочерний виджет окна: не отдельное окно (важно для тайлеров)
  popup_->setObjectName(QStringLiteral("Overlay"));
  popup_->installEventFilter(this);
  popupRows_ = new QVBoxLayout(popup_);
  popupRows_->setContentsMargins(14, 10, 14, 10);
  popupRows_->setSpacing(8);
  more_ = new QLabel;
  more_->setObjectName(QStringLiteral("PreviewCaption"));
  popupRows_->addWidget(more_);
  popup_->hide();
}

void OperationsPanel::syncRows(const QList<OperationQueue::JobInfo> &infos) {
  constexpr int kMaxRows = 8;
  const int shown = std::min(kMaxRows, static_cast<int>(infos.size()));
  QSet<int> ids;
  for (int k = 0; k < shown; ++k) {
    ids.insert(infos[k].id);
  }
  for (auto it = byId_.begin(); it != byId_.end();) {
    if (ids.contains(it.key())) {
      ++it;
    } else {
      it.value()->deleteLater();
      it = byId_.erase(it);
    }
  }
  for (int k = 0; k < shown; ++k) {
    OpRow *row = byId_.value(infos[k].id, nullptr);
    if (row == nullptr) {
      row = new OpRow(queue_, popup_);
      byId_.insert(infos[k].id, row);
      popupRows_->insertWidget(popupRows_->count() - 1, row); // перед подписью «…and N more»
    }
    row->update(infos[k]);
  }
  more_->setVisible(infos.size() > shown);
  more_->setText(tr("…and %1 more").arg(infos.size() - shown));
}

void OperationsPanel::showPopup() {
  ensurePopup();
  syncRows(queue_->jobs());
  popup_->show();
  reposition();
  popup_->raise();
}

void OperationsPanel::reposition() {
  QWidget *w = window();
  popup_->setFixedWidth(std::clamp(w->width() - 32, 320, 520));
  popup_->layout()->activate();
  popup_->adjustSize();
  const QPoint br = badge_->mapTo(w, QPoint(badge_->width(), 0)); // правый верхний угол кнопки
  popup_->move(std::max(8, br.x() - popup_->width()), std::max(8, br.y() - popup_->height() - 6));
}

bool OperationsPanel::eventFilter(QObject *o, QEvent *e) {
  if (o == badge_ || (popup_ != nullptr && o == popup_)) {
    if (e->type() == QEvent::Enter) {
      hideTimer_->stop();
      if (o == badge_) {
        showPopup();
      }
    } else if (e->type() == QEvent::Leave) {
      hideTimer_->start();
    }
  }
  return QFrame::eventFilter(o, e);
}