#include "SettingsPanel.hpp"
#include "CloseButton.hpp"
#include "Icons.hpp"
#include "Keymap.hpp"
#include "Plugins.hpp"
#include "Settings.hpp"
#include "Theme.hpp"
#include <QAbstractButton>
#include <QDebug>
#include <QAbstractSpinBox>
#include <QApplication>
#include <QButtonGroup>
#include <QComboBox>
#include <QCoreApplication>
#include <QFontDatabase>
#include <QWheelEvent>
#include <QDesktopServices>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QListWidget>
#include <QScreen>
#include <QLineEdit>
#include <QPainter>
#include <QPushButton>
#include <QScrollArea>
#include <QSettings>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QStackedWidget>
#include <QStyledItemDelegate>
#include <QTimer>
#include <QUrl>
#include <QVBoxLayout>
#include <algorithm>
#include <functional>
#include <memory>
#include <string_view>
#include "Anim.hpp"

namespace {
QString chipStyle() {
  // The chip with the keyboard focus gets a light tint of the accent color: a frame would only repeat
  // the accent border of the chosen chip.
  QColor tint = mango::theme::accent;
  tint.setAlpha(48);
  return QStringLiteral("QPushButton{padding:4px 10px;outline:none;}QPushButton:checked{border-color:%1;color:%1;}"
                        "QPushButton:focus{background:rgba(%2,%3,%4,%5);}")
      .arg(mango::theme::accent.name())
      .arg(tint.red())
      .arg(tint.green())
      .arg(tint.blue())
      .arg(tint.alpha());
}

QLabel *dim(const QString &t) {
  auto *l = new QLabel(t);
  l->setWordWrap(true);
  l->setStyleSheet(QStringLiteral("color:%1;background:transparent;").arg(mango::theme::textDim.name()));
  return l;
}

QLabel *heading(const QString &t) {
  auto *l = new QLabel(t.toUpper());
  QFont f = l->font();
  f.setBold(true);
  f.setPixelSize(11);
  f.setLetterSpacing(QFont::AbsoluteSpacing, 0.8);
  l->setFont(f);
  l->setStyleSheet(QStringLiteral("color:%1;background:transparent;").arg(mango::theme::textDim.name()));
  return l;
}

QPushButton *chip(const QString &t, bool checkable) {
  auto *b = new QPushButton(t);
  b->setCheckable(checkable);
  b->setFocusPolicy(Qt::TabFocus);
  b->setStyleSheet(chipStyle());
  return b;
}

// A plain container: the global QSS paints every QWidget, the selector keeps the buttons inside untouched.
QWidget *plain(const QString &name) {
  auto *w = new QWidget;
  w->setObjectName(name);
  w->setStyleSheet(QStringLiteral("#%1{background:transparent;}").arg(name));
  return w;
}

QWidget *scrollPage(QWidget *inner) {
  auto *sa = new QScrollArea;
  sa->setWidgetResizable(true);
  sa->setFrameShape(QFrame::NoFrame);
  sa->setFocusPolicy(Qt::NoFocus);
  sa->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
  sa->setStyleSheet(QStringLiteral("QScrollArea{background:transparent;}"));
  sa->viewport()->setStyleSheet(QStringLiteral("background:transparent;"));
  sa->setWidget(inner);
  return sa;
}

void openFolder(const QString &path) { QDesktopServices::openUrl(QUrl::fromLocalFile(path)); }

// A theme as a card: a small picture of the window in the colors of that theme, the name and the author.
// Still a (checkable) button, so the keyboard navigation of the card treats it like any other button.
class ThemeCard : public QPushButton {
public:
  explicit ThemeCard(const mango::theme::Theme &t) : QPushButton(t.name), t_(t) {
    setCheckable(true);
    setFocusPolicy(Qt::TabFocus);
    setCursor(Qt::PointingHandCursor);
    setAttribute(Qt::WA_Hover);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    setMinimumWidth(112);
    setFixedHeight(110);
  }

protected:
  void paintEvent(QPaintEvent *) override {
    namespace th = mango::theme;
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    const double rad = th::metrics::radiusSmall;
    const QRectF r = QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5);
    p.setPen(QPen(isChecked() || underMouse() ? th::accent : th::border, 1));
    p.setBrush(th::surface);
    p.drawRoundedRect(r, rad, rad);
    if (hasFocus()) { // the keyboard: a light tint of the accent
      QColor tint = th::accent;
      tint.setAlpha(48);
      p.setPen(Qt::NoPen);
      p.setBrush(tint);
      p.drawRoundedRect(r, rad, rad);
    }

    drawPreview(p, QRectF(r.left() + 8, r.top() + 8, r.width() - 16, 58));

    QFont bold = font();
    bold.setBold(true);
    p.setFont(bold);
    const QRectF nameRect(r.left() + 8, r.top() + 72, r.width() - 16, 16);
    p.setPen(th::text);
    p.drawText(nameRect, Qt::AlignLeft | Qt::AlignVCenter,
               QFontMetrics(bold).elidedText(t_.name, Qt::ElideRight, qRound(nameRect.width())));

    if (!t_.author.isEmpty()) {
      QFont small = font();
      if (small.pixelSize() > 0) {
        small.setPixelSize(std::max(9, small.pixelSize() - 2));
      } else {
        small.setPointSizeF(std::max(7.0, small.pointSizeF() - 1.5));
      }
      p.setFont(small);
      p.setPen(th::textDim);
      const QRectF authorRect(r.left() + 8, r.top() + 88, r.width() - 16, 14);
      p.drawText(authorRect, Qt::AlignLeft | Qt::AlignVCenter,
                 QFontMetrics(small).elidedText(QObject::tr("by %1").arg(t_.author), Qt::ElideRight,
                                                qRound(authorRect.width())));
    }
  }

private:
  // The window of the theme in miniature: a sidebar and a list with four rows, the second one selected.
  void drawPreview(QPainter &p, const QRectF &pv) const {
    const double rr = std::min(static_cast<double>(t_.radiusSmall), 5.0);
    p.setPen(QPen(t_.border, 1));
    p.setBrush(t_.bg);
    p.drawRoundedRect(pv, rr, rr);

    const QRectF side(pv.left() + 4, pv.top() + 4, 16, pv.height() - 8);
    p.setBrush(t_.surface);
    p.drawRoundedRect(side, rr, rr);
    p.setPen(Qt::NoPen);
    p.setBrush(t_.textDim);
    for (int i = 0; i < 3; ++i) {
      p.drawRoundedRect(QRectF(side.left() + 3, side.top() + 6 + i * 8, 10, 2.5), 1, 1);
    }

    const double listLeft = side.right() + 4;
    const QRectF list(listLeft, pv.top() + 4, pv.right() - 4 - listLeft, pv.height() - 8);
    p.setPen(QPen(t_.border, 1));
    p.setBrush(t_.surface);
    p.drawRoundedRect(list, rr, rr);
    p.setPen(Qt::NoPen);
    const double rowH = (list.height() - 6) / 4.0;
    for (int i = 0; i < 4; ++i) {
      const QRectF row(list.left() + 3, list.top() + 3 + i * rowH, list.width() - 6, rowH - 1.5);
      if (i == 1) { // the selected row
        p.setBrush(t_.elevated);
        p.drawRoundedRect(row, 1.5, 1.5);
        p.setBrush(t_.accent);
        p.drawRect(QRectF(row.left(), row.top() + 1, 1.8, row.height() - 2));
      }
      p.setBrush(i < 2 ? t_.accent : t_.textDim); // folders first
      p.drawRoundedRect(QRectF(row.left() + 5, row.center().y() - 2, 4, 4), 1, 1);
      p.setBrush(i == 1 ? t_.text : t_.textDim);
      p.drawRoundedRect(QRectF(row.left() + 12, row.center().y() - 1, row.width() * (0.55 - i * 0.08), 2), 1, 1);
    }
  }

  mango::theme::Theme t_;
};

// The key "as on a Latin layout": a shortcut recorded on a Russian layout must work on any layout.
int latinKeyOf(const QKeyEvent *e) {
  const int k = e->key();
  if (k < 0x80 || k >= 0x01000000) {
    return k; // ASCII and special keys are taken as they are
  }
  const quint32 sc = e->nativeScanCode(); // xkb codes (evdev + 8) of the letter rows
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
  return k;
}

// The button of a shortcut: a click starts the recording, the next combination of keys is the new shortcut.
class KeyCaptureButton : public QPushButton {
public:
  // Returns true when the shortcut is accepted (the recording ends), false to go on recording.
  std::function<bool(const QKeySequence &)> onCaptured;
  std::function<void()> onStopped;
  QKeySequence pending; // a combination used by another action, waiting for a second press to be taken over

  bool capturing() const { return capturing_; }

  void startCapture() {
    setFocus(Qt::OtherFocusReason); // a click does not give the focus to this button, the keys must come here
    capturing_ = true;
    pending = QKeySequence();
    setText(QObject::tr("Press the keys…"));
    setStyleSheet(chipStyle() +
                  QStringLiteral("QPushButton{border-color:%1;color:%1;}").arg(mango::theme::accent.name()));
  }

  void stopCapture() {
    capturing_ = false;
    pending = QKeySequence();
    setStyleSheet(chipStyle());
    if (onStopped) {
      onStopped();
    }
  }

protected:
  // Tab is a key like any other while recording.
  bool focusNextPrevChild(bool next) override { return capturing_ ? false : QPushButton::focusNextPrevChild(next); }

  void focusOutEvent(QFocusEvent *e) override {
    QPushButton::focusOutEvent(e);
    if (capturing_) {
      stopCapture();
    }
  }

  void keyPressEvent(QKeyEvent *e) override {
    if (!capturing_) {
      QPushButton::keyPressEvent(e);
      return;
    }
    e->accept();
    const int key = e->key();
    if (key == Qt::Key_Control || key == Qt::Key_Shift || key == Qt::Key_Alt || key == Qt::Key_Meta ||
        key == Qt::Key_AltGr || key == Qt::Key_unknown) {
      return; // a modifier alone is not a shortcut yet
    }
    const Qt::KeyboardModifiers mods = e->modifiers();
    if (mods == Qt::NoModifier) {
      if (key == Qt::Key_Escape) {
        stopCapture();
        return;
      }
      if (key == Qt::Key_Backspace || key == Qt::Key_Delete) {
        if (onCaptured) {
          onCaptured(QKeySequence()); // not assigned
        }
        stopCapture();
        return;
      }
    }
    int k = latinKeyOf(e);
    Qt::KeyboardModifiers m = mods & (Qt::ControlModifier | Qt::AltModifier | Qt::MetaModifier);
    const QString typed = e->text();
    if (k == Qt::Key_Backtab) {
      k = Qt::Key_Tab;
      m |= Qt::ShiftModifier;
    } else if ((mods & Qt::ShiftModifier) &&
               (typed.isEmpty() || !typed.at(0).isPrint() || typed.at(0).isLetterOrNumber() || typed.at(0).isSpace())) {
      m |= Qt::ShiftModifier; // Shift counts unless it only types a sign
    }
    const QKeySequence seq(QKeyCombination(m, static_cast<Qt::Key>(k)));
    if (!onCaptured || onCaptured(seq)) {
      stopCapture();
    }
  }

private:
  bool capturing_ = false;
};

// A row of the choice lists: the chosen row is lit with the accent, the row under the mouse a little. Fonts are
// written in their own font; the icon lists get a strip of sample icons on the right.
class PickDelegate : public QStyledItemDelegate {
public:
  static constexpr int kStripW = 100;
  bool fontRows = false;
  std::function<void(QPainter *, const QRect &, const QString &)> decorate;

  explicit PickDelegate(QObject *parent) : QStyledItemDelegate(parent) {}

  QSize sizeHint(const QStyleOptionViewItem &, const QModelIndex &) const override { return QSize(100, 28); }

  void paint(QPainter *p, const QStyleOptionViewItem &opt, const QModelIndex &idx) const override {
    namespace th = mango::theme;
    p->save();
    p->setRenderHint(QPainter::Antialiasing);
    const QRect r = opt.rect.adjusted(2, 1, -2, -1);
    const bool sel = opt.state.testFlag(QStyle::State_Selected);
    const bool hov = opt.state.testFlag(QStyle::State_MouseOver);
    if (sel || hov) {
      QColor c = sel ? th::accent : th::textDim;
      c.setAlpha(sel ? 70 : 32);
      p->setPen(Qt::NoPen);
      p->setBrush(c);
      p->drawRoundedRect(r, th::metrics::radiusSmall, th::metrics::radiusSmall);
    }
    if (sel) {
      p->setPen(Qt::NoPen);
      p->setBrush(th::accent);
      p->drawRoundedRect(QRectF(r.left(), r.top() + 5, 3, r.height() - 10), 1.5, 1.5);
    }
    const QString value = idx.data(Qt::UserRole).toString();
    QFont f = opt.font;
    if (fontRows && !value.isEmpty()) {
      f = QFont(value);
      if (opt.font.pixelSize() > 0) {
        f.setPixelSize(opt.font.pixelSize());
      } else {
        f.setPointSizeF(opt.font.pointSizeF());
      }
    }
    int right = r.right() - 8;
    if (decorate) {
      const QRect dr(r.right() - 8 - kStripW, r.top(), kStripW, r.height());
      decorate(p, dr, value);
      right = dr.left() - 8;
    }
    p->setFont(f);
    p->setPen(th::text);
    const QRect tr(r.left() + 12, r.top(), std::max(20, right - r.left() - 12), r.height());
    p->drawText(tr, Qt::AlignVCenter | Qt::AlignLeft, QFontMetrics(f).elidedText(idx.data().toString(), Qt::ElideRight, tr.width()));
    p->restore();
  }
};

// A list to choose from: a field to search and a short list with a scroll bar. It is a popup of its own, so its keys
// (type to search, Up / Down, PageUp / PageDown, Enter, Esc) do not move the focus in the card.
class PickPopup : public QFrame {
public:
  struct Item {
    QString label;
    QString value;
  };
  std::function<void(const QString &)> onPicked;

  PickPopup(QWidget *parent, const QList<Item> &items, const QString &current, const QString &searchHint)
      : QFrame(parent, Qt::Popup) {
    setObjectName(QStringLiteral("Overlay"));
    setAttribute(Qt::WA_DeleteOnClose);
    auto *v = new QVBoxLayout(this);
    v->setContentsMargins(8, 8, 8, 8);
    v->setSpacing(6);
    search_ = new QLineEdit;
    search_->setPlaceholderText(searchHint);
    list_ = new QListWidget;
    list_->setFocusPolicy(Qt::NoFocus);
    list_->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    list_->setUniformItemSizes(true);
    list_->setMouseTracking(true);
    list_->setFixedHeight(8 * 28 + 4);
    delegate_ = new PickDelegate(this);
    list_->setItemDelegate(delegate_);
    v->addWidget(search_);
    v->addWidget(list_);

    for (const Item &item : items) {
      auto *it = new QListWidgetItem(item.label, list_);
      it->setData(Qt::UserRole, item.value);
    }
    for (int i = 0; i < list_->count(); ++i) {
      if (list_->item(i)->data(Qt::UserRole).toString() == current) {
        list_->setCurrentRow(i);
        break;
      }
    }
    if (list_->currentRow() < 0 && list_->count() > 0) {
      list_->setCurrentRow(0);
    }
    if (list_->currentItem() != nullptr) {
      list_->scrollToItem(list_->currentItem(), QAbstractItemView::PositionAtCenter);
    }
    connect(search_, &QLineEdit::textChanged, this, [this](const QString &t) { applyFilter(t); });
    connect(list_, &QListWidget::itemClicked, this, [this](QListWidgetItem *it) { pick(it); });
    search_->installEventFilter(this);
  }

  void setFontRows(bool on) { delegate_->fontRows = on; }
  void setDecorate(std::function<void(QPainter *, const QRect &, const QString &)> f) { delegate_->decorate = std::move(f); }
  void focusSearch() { search_->setFocus(Qt::PopupFocusReason); }

protected:
  bool eventFilter(QObject *o, QEvent *e) override {
    if (o == search_ && e->type() == QEvent::KeyPress) {
      switch (static_cast<QKeyEvent *>(e)->key()) {
      case Qt::Key_Down:
        step(1);
        return true;
      case Qt::Key_Up:
        step(-1);
        return true;
      case Qt::Key_PageDown:
        step(8);
        return true;
      case Qt::Key_PageUp:
        step(-8);
        return true;
      case Qt::Key_Return:
      case Qt::Key_Enter:
        pick(list_->currentItem());
        return true;
      case Qt::Key_Escape:
        close();
        return true;
      default:
        break;
      }
    }
    return QFrame::eventFilter(o, e);
  }

private:
  void applyFilter(const QString &t) {
    const QString needle = t.trimmed();
    QListWidgetItem *first = nullptr;
    for (int i = 0; i < list_->count(); ++i) {
      QListWidgetItem *it = list_->item(i);
      const bool show = needle.isEmpty() || it->text().contains(needle, Qt::CaseInsensitive);
      it->setHidden(!show);
      if (show && first == nullptr) {
        first = it;
      }
    }
    if (first != nullptr) {
      list_->setCurrentItem(first);
      list_->scrollToItem(first, QAbstractItemView::EnsureVisible);
    }
  }

  // Moves over the items that are not hidden by the search; the list follows the chosen one.
  void step(int d) {
    const int dir = d > 0 ? 1 : -1;
    int left = std::abs(d);
    int target = list_->currentRow();
    for (int i = target + dir; i >= 0 && i < list_->count() && left > 0; i += dir) {
      if (!list_->item(i)->isHidden()) {
        target = i;
        --left;
      }
    }
    list_->setCurrentRow(target);
    if (list_->currentItem() != nullptr) {
      list_->scrollToItem(list_->currentItem(), QAbstractItemView::EnsureVisible);
    }
  }

  void pick(QListWidgetItem *it) {
    if (it == nullptr) {
      return;
    }
    if (onPicked) {
      onPicked(it->data(Qt::UserRole).toString());
    }
    close();
  }

  QLineEdit *search_ = nullptr;
  QListWidget *list_ = nullptr;
  PickDelegate *delegate_ = nullptr;
};

// The button that opens a list: the text of the choice on the left, optionally a strip of sample icons on the right.
class PickButton : public QPushButton {
public:
  std::function<QString()> token; // icons: what to draw on the right

  PickButton() {
    setFocusPolicy(Qt::TabFocus);
    setStyleSheet(chipStyle() + QStringLiteral("QPushButton{text-align:left;padding:6px 12px;}"));
  }

protected:
  void paintEvent(QPaintEvent *e) override {
    QPushButton::paintEvent(e);
    if (!token) {
      return;
    }
    const qreal dpr = devicePixelRatioF();
    const QPixmap strip = mango::icons::sampleStrip(token(), 16, dpr);
    QPainter p(this);
    p.drawPixmap(QPoint(width() - 14 - qRound(strip.width() / dpr), (height() - qRound(strip.height() / dpr)) / 2), strip);
  }
};

// Opens the list under the button (above it when there is no room below).
void showPopup(PickPopup *pop, QWidget *anchor) {
  pop->setFixedWidth(std::max(320, anchor->width()));
  pop->adjustSize();
  QPoint at = anchor->mapToGlobal(QPoint(0, anchor->height() + 2));
  const QRect avail = anchor->screen()->availableGeometry();
  if (at.y() + pop->height() > avail.bottom()) {
    at.setY(anchor->mapToGlobal(QPoint(0, -pop->height() - 2)).y());
  }
  at.setX(std::clamp(at.x(), avail.left(), std::max(avail.left(), avail.right() - pop->width())));
  pop->move(at);
  pop->show();
  pop->raise();
  pop->focusSearch();
}

// A group of rows that depends on another option: it grows and fades in, or fades and shrinks away.
void fadeGroup(QWidget *box, bool show) {
  const auto running = box->findChildren<QVariantAnimation *>(QString(), Qt::FindDirectChildrenOnly);
  for (QVariantAnimation *x : running) {
    x->stop();
  }
  if (!mango::anim::cards()) {
    box->setGraphicsEffect(nullptr);
    box->setMaximumHeight(QWIDGETSIZE_MAX);
    box->setVisible(show);
    return;
  }
  const int full = box->isVisible() ? box->height()
                                    : (box->layout() != nullptr ? box->layout()->sizeHint().height() : box->sizeHint().height());
  if (show && !box->isVisible()) {
    box->setMaximumHeight(0);
    box->show();
  }
  auto *fx = new QGraphicsOpacityEffect(box);
  fx->setOpacity(show ? 0.0 : 1.0);
  box->setGraphicsEffect(fx);
  auto *a = new QVariantAnimation(box);
  a->setStartValue(show ? 0.0 : 1.0);
  a->setEndValue(show ? 1.0 : 0.0);
  a->setDuration(mango::anim::scaled(show ? 200 : 140));
  a->setEasingCurve(show ? QEasingCurve::OutCubic : QEasingCurve::InCubic);
  const QPointer<QGraphicsOpacityEffect> guard(fx);
  QObject::connect(a, &QVariantAnimation::valueChanged, box, [box, guard, full](const QVariant &v) {
    const double t = v.toDouble();
    if (guard) {
      guard->setOpacity(t);
    }
    box->setMaximumHeight(qRound(full * t));
  });
  QObject::connect(a, &QAbstractAnimation::finished, box, [box, show] {
    box->setGraphicsEffect(nullptr);
    box->setMaximumHeight(QWIDGETSIZE_MAX);
    box->setVisible(show);
  });
  a->start(QAbstractAnimation::DeleteWhenStopped);
}

// The title of an icon theme of the system by its id (the list of themes is read once).
QString iconThemeTitle(const QString &id) {
  static const QList<QPair<QString, QString>> themes = mango::icons::systemThemes();
  for (const auto &t : themes) {
    if (t.first == id) {
      return t.second;
    }
  }
  return id;
}
} // namespace

SettingsPanel::SettingsPanel(QWidget *host, PluginManager *plugins)
    : QFrame(host), host_(host), plugins_(plugins) {
  setObjectName(QStringLiteral("Overlay"));
  setFocusPolicy(Qt::StrongFocus);
  setFixedSize(std::clamp(host->width() * 5 / 8, 560, 760), std::clamp(host->height() * 3 / 4, 420, 620));

  auto *root = new QVBoxLayout(this);
  root->setContentsMargins(16, 12, 10, 14);
  root->setSpacing(10);

  auto *header = new QHBoxLayout;
  auto *title = new QLabel(tr("Settings"));
  QFont f = title->font();
  f.setBold(true);
  title->setFont(f);
  auto *closeBtn = new CloseButton;
  closeBtn->setFixedSize(24, 24);
  closeBtn->setFocusPolicy(Qt::NoFocus);
  connect(closeBtn, &QAbstractButton::clicked, this, &SettingsPanel::dismiss);
  header->addWidget(title, 1);
  header->addWidget(closeBtn, 0, Qt::AlignTop);
  root->addLayout(header);

  auto *line = new QFrame;
  line->setFixedHeight(1);
  line->setStyleSheet(QStringLiteral("background:%1;").arg(mango::theme::border.name()));
  root->addWidget(line);

  struct PageDef {
    QString id, title;
  };
  const QList<PageDef> defs = {
    {QStringLiteral("general"), tr("General")},     {QStringLiteral("appearance"), tr("Appearance")},
    {QStringLiteral("animation"), tr("Animation")}, {QStringLiteral("files"), tr("Files")},
    {QStringLiteral("keyboard"), tr("Keyboard")},   {QStringLiteral("plugins"), tr("Plugins")},
    {QStringLiteral("about"), tr("About")},
};

  auto *body = new QHBoxLayout;
  body->setSpacing(14);
  QWidget *navBox = plain(QStringLiteral("SettingsNav"));
  navBox->setFixedWidth(128);
  auto *nav = new QVBoxLayout(navBox);
  nav->setContentsMargins(0, 0, 0, 0);
  nav->setSpacing(4);
  auto *stack = new QStackedWidget;
  stack->setObjectName(QStringLiteral("SettingsStack"));
  stack_ = stack;
  stack->setStyleSheet(QStringLiteral("#SettingsStack{background:transparent;}"));
  auto *group = new QButtonGroup(this);
  group->setExclusive(true);
  const int last = std::clamp(QSettings().value(QStringLiteral("ui/settingsPage"), 0).toInt(), 0,
                              static_cast<int>(defs.size()) - 1);
  for (int i = 0; i < defs.size(); ++i) {
    QPushButton *b = chip(defs[i].title, true);
    b->setStyleSheet(chipStyle() + QStringLiteral("QPushButton{text-align:left;padding:6px 12px;}"));
    group->addButton(b);
    navButtons_.append(b);
    nav->addWidget(b);
    stack->addWidget(buildPage(defs[i].id));
    connect(b, &QPushButton::clicked, this, [stack, i] {
      stack->setCurrentIndex(i);
      QSettings().setValue(QStringLiteral("ui/settingsPage"), i);
    });
    b->setChecked(i == last);
  }
  stack->setCurrentIndex(last);
  nav->addStretch(1);
  body->addWidget(navBox);
  body->addWidget(stack, 1);
  root->addLayout(body, 1);

  connect(&Settings::instance(), &Settings::changed, this, [this](const QString &key) {
    const auto it = sync_.constFind(key);
    if (it != sync_.constEnd()) {
      it.value()();
    }
  });
  auto &tm = mango::theme::ThemeManager::instance();
  connect(&tm, &mango::theme::ThemeManager::changed, this, [this] { syncThemes(); });
  connect(&tm, &mango::theme::ThemeManager::listChanged, this, [this] { rebuildThemes(); });

  host_->installEventFilter(this);
  qApp->installEventFilter(this); // the keys of the card (removed together with it)
  reposition();
  show();
  raise();
  mango::anim::appear(this);
  if (last < navButtons_.size()) {
    navButtons_[last]->setFocus(Qt::TabFocusReason);
  } else {
    setFocus();
  }
}

// ---------- Pages ----------

QWidget *SettingsPanel::buildPage(const QString &id) {
  QWidget *w = plain(QStringLiteral("SettingsPage"));
  auto *lay = new QVBoxLayout(w);
  lay->setContentsMargins(0, 4, 18, 4);
  lay->setSpacing(10);
  if (id == QLatin1String("appearance")) {
    addThemes(lay);
  }
  addOptions(lay, id);
  if (id == QLatin1String("keyboard")) {
    addShortcuts(lay);
  } else if (id == QLatin1String("plugins")) {
    addPlugins(lay);
  } else if (id == QLatin1String("about")) {
    addAbout(lay);
  }
  lay->addStretch(1);
  return scrollPage(w);
}

void SettingsPanel::addOptions(QVBoxLayout *lay, const QString &page) {
  QString section;
  for (const settings::Option &o : settings::all()) {
    if (o.page != page) {
      continue;
    }
    if (o.section != section) {
      section = o.section;
      lay->addSpacing(6);
      lay->addWidget(heading(section));
    }
    if (o.dependsOn.isEmpty()) {
      addRow(lay, o);
      continue;
    }
    QWidget *box = plain(QStringLiteral("SettingsGroup"));
    auto *inner = new QVBoxLayout(box);
    inner->setContentsMargins(0, 0, 0, 0);
    inner->setSpacing(10);
    addRow(inner, o);
    lay->addWidget(box);
    const QString dep = o.dependsOn;
    box->setVisible(Settings::instance().flag(dep));
    connect(&Settings::instance(), &Settings::changed, box, [box, dep](const QString &key) {
      if (key == dep) {
        fadeGroup(box, Settings::instance().flag(dep));
      }
    });
  }
}

void SettingsPanel::addRow(QVBoxLayout *lay, const settings::Option &o) {
  const QString key = o.key;
  auto *names = new QVBoxLayout;
  names->setSpacing(1);
  names->addWidget(new QLabel(o.title));
  if (!o.hint.isEmpty()) {
    names->addWidget(dim(o.hint));
  }

  switch (o.type) {
  case settings::Type::Bool: {
    auto *row = new QHBoxLayout;
    QPushButton *b = chip(QString(), true);
    b->setMinimumWidth(56);
    connect(b, &QPushButton::toggled, this, [key](bool on) { Settings::instance().set(key, on); });
    row->addLayout(names, 1);
    row->addWidget(b, 0, Qt::AlignVCenter);
    lay->addLayout(row);
    sync_.insert(key, [b, key] {
      const bool on = Settings::instance().flag(key);
      const QSignalBlocker block(b);
      b->setChecked(on);
      b->setText(on ? QObject::tr("On") : QObject::tr("Off"));
    });
    break;
  }
  case settings::Type::Choice: {
    lay->addLayout(names);
    if (key == QLatin1String("ui/language")) {
      // The languages as a drop-down list instead of a grid of buttons: it takes one line.
      auto *pick = new PickButton;
      const QStringList langValues = o.values;
      const QStringList langLabels = o.labels;
      connect(pick, &QPushButton::clicked, this, [this, pick, key, langValues, langLabels] {
        QList<PickPopup::Item> items;
        for (int i = 0; i < langValues.size(); ++i) {
          items.append({langLabels.value(i, langValues[i]), langValues[i]});
        }
        auto *pop = new PickPopup(host_, items, Settings::instance().text(key), QObject::tr("Search…"));
        pop->onPicked = [key](const QString &v) { Settings::instance().set(key, v); };
        showPopup(pop, pick);
      });
      lay->addWidget(pick);
      sync_.insert(key, [pick, key, langValues, langLabels] {
        const QString cur = Settings::instance().text(key);
        pick->setText(langLabels.value(langValues.indexOf(cur), cur) + QStringLiteral("  ▾"));
      });
      break;
    }
    if (key == QLatin1String("appearance/iconStyle")) {
      // The built-in styles and the icon themes of the system in one list; every row shows how its icons look.
      auto *pick = new PickButton;
      pick->token = [] {
        const QString id = Settings::instance().text(QStringLiteral("appearance/iconTheme"));
        if (id.isEmpty()) {
          return QString(QStringLiteral("style:") + Settings::instance().text(QStringLiteral("appearance/iconStyle")));
        }
        return QString(QStringLiteral("theme:") + id);
      };
      const QStringList styleValues = o.values;
      const QStringList styleLabels = o.labels;
      connect(pick, &QPushButton::clicked, this, [this, pick, styleValues, styleLabels] {
        QList<PickPopup::Item> items;
        for (int i = 0; i < styleValues.size(); ++i) {
          items.append({QObject::tr("%1 (built-in)").arg(styleLabels.value(i)), QStringLiteral("style:") + styleValues[i]});
        }
        for (const auto &t : mango::icons::systemThemes()) {
          items.append({t.second, QStringLiteral("theme:") + t.first});
        }
        auto *pop = new PickPopup(host_, items, pick->token(), QObject::tr("Search…"));
        pop->setDecorate([](QPainter *p, const QRect &r, const QString &token) {
          const qreal dpr = p->device()->devicePixelRatioF();
          const QPixmap strip = mango::icons::sampleStrip(token, 16, dpr);
          p->drawPixmap(QPoint(r.left(), r.top() + (r.height() - qRound(strip.height() / dpr)) / 2), strip);
        });
        pop->onPicked = [](const QString &token) {
          auto &s = Settings::instance();
          if (token.startsWith(QLatin1String("theme:"))) {
            s.set(QStringLiteral("appearance/iconTheme"), token.mid(6));
          } else {
            s.set(QStringLiteral("appearance/iconTheme"), QString());
            s.set(QStringLiteral("appearance/iconStyle"), token.mid(6));
          }
        };
        showPopup(pop, pick);
      });
      lay->addWidget(pick);
      const auto refresh = [pick, styleValues, styleLabels] {
        const QString t = pick->token();
        const QString shown = t.startsWith(QLatin1String("theme:"))
                                  ? iconThemeTitle(t.mid(6))
                                  : QObject::tr("%1 (built-in)").arg(styleLabels.value(styleValues.indexOf(t.mid(6))));
        pick->setText(shown + QStringLiteral("  ▾"));
        pick->update();
      };
      sync_.insert(key, refresh);
      sync_.insert(QStringLiteral("appearance/iconTheme"), refresh);
      break;
    }
    auto *grid = new QGridLayout;
    grid->setSpacing(6);
    auto *group = new QButtonGroup(this);
    group->setExclusive(true);
    QList<QPushButton *> chips;
    for (int i = 0; i < o.values.size(); ++i) {
      QPushButton *b = chip(i < o.labels.size() ? o.labels[i] : o.values[i], true);
      const QString v = o.values[i];
      b->setProperty("value", v);
      group->addButton(b);
      grid->addWidget(b, i / 2, i % 2);
      chips.append(b);
      connect(b, &QPushButton::clicked, this, [key, v] { Settings::instance().set(key, v); });
    }
    grid->setColumnStretch(2, 1);
    lay->addLayout(grid);
    sync_.insert(key, [chips, key] {
      const QString cur = Settings::instance().text(key);
      for (QPushButton *b : chips) {
        b->setChecked(b->property("value").toString() == cur);
      }
    });
    break;
  }
  case settings::Type::Int: {
    auto *row = new QHBoxLayout;
    auto *sp = new QSpinBox;
    sp->setRange(o.min, o.max);
    sp->setSuffix(o.suffix);
    sp->setMinimumWidth(120);
    connect(sp, &QSpinBox::valueChanged, this, [key](int v) { Settings::instance().set(key, v); });
    row->addLayout(names, 1);
    row->addWidget(sp, 0, Qt::AlignVCenter);
    lay->addLayout(row);
    sync_.insert(key, [sp, key] {
      const QSignalBlocker block(sp);
      sp->setValue(Settings::instance().number(key));
    });
    break;
  }
  case settings::Type::Text: {
    lay->addLayout(names);
    if (o.fontPicker) {
      const QString none = o.placeholder; // the first item: the font of the theme
      auto *pick = new PickButton;
      auto *sample = new QLabel(QStringLiteral("Aa Bb Cc 0123 — Ебони"));
      sample->setStyleSheet(QStringLiteral("background:transparent;"));
      connect(pick, &QPushButton::clicked, this, [this, key, pick, none] {
        QList<PickPopup::Item> items;
        items.append({none, QString()});
        for (const QString &family : QFontDatabase::families()) {
          items.append({family, family});
        }
        auto *pop = new PickPopup(host_, items, Settings::instance().text(key), QObject::tr("Search fonts…"));
        pop->setFontRows(true);
        pop->onPicked = [key](const QString &family) { Settings::instance().set(key, family); };
        showPopup(pop, pick);
      });
      lay->addWidget(pick);
      lay->addWidget(sample);
      sync_.insert(key, [pick, sample, key, none] {
        const QString v = Settings::instance().text(key);
        const bool installed = v.isEmpty() || QFontDatabase::families().contains(v, Qt::CaseInsensitive);
        const QString shown = v.isEmpty() ? none : (installed ? v : QString(v + QObject::tr(" (not installed)")));
        pick->setText(shown + QStringLiteral("  ▾"));
        QFont f = v.isEmpty() ? QFont() : QFont(v);
        f.setPixelSize(15);
        sample->setFont(f);
      });
      break;
    }
    auto *le = new QLineEdit;
    le->setPlaceholderText(o.placeholder);
    connect(le, &QLineEdit::textChanged, this, [key](const QString &t) { Settings::instance().set(key, t.trimmed()); });
    lay->addWidget(le);
    sync_.insert(key, [le, key] {
      const QString v = Settings::instance().text(key);
      if (le->text().trimmed() != v) {
        const QSignalBlocker block(le);
        le->setText(v);
      }
    });
    break;
  }
  }
  const auto it = sync_.constFind(key);
  if (it != sync_.constEnd()) {
    it.value()();
  }
}

void SettingsPanel::addThemes(QVBoxLayout *lay) {
  lay->addWidget(heading(tr("Theme")));
  themeBox_ = plain(QStringLiteral("ThemeBox"));
  auto *grid = new QGridLayout(themeBox_);
  grid->setContentsMargins(0, 0, 0, 0);
  grid->setSpacing(6);
  lay->addWidget(themeBox_);
  rebuildThemes();
}

void SettingsPanel::rebuildThemes() {
  auto &tm = mango::theme::ThemeManager::instance();
  auto *grid = qobject_cast<QGridLayout *>(themeBox_->layout());
  while (QLayoutItem *it = grid->takeAt(0)) {
    delete it->widget();
    delete it;
  }
  const QList<mango::theme::Theme> themes = tm.themes();
  for (int i = 0; i < themes.size(); ++i) {
    auto *card = new ThemeCard(themes[i]);
    grid->addWidget(card, i / 3, i % 3);
    const QString n = themes[i].name;
    connect(card, &QPushButton::clicked, this, [this, n] {
      emit themeRequested(n);
      syncThemes(); // the card of the current theme must stay checked
    });
  }
  for (int c = 0; c < 3; ++c) {
    grid->setColumnStretch(c, 1);
  }
  syncThemes();
}

void SettingsPanel::syncThemes() {
  const QString cur = mango::theme::ThemeManager::instance().current().name;
  for (QPushButton *b : themeBox_->findChildren<QPushButton *>()) {
    b->setChecked(b->text().compare(cur, Qt::CaseInsensitive) == 0);
    b->update(); // the colors of the cards follow the theme
  }
}

void SettingsPanel::addShortcuts(QVBoxLayout *lay) {
  lay->addSpacing(6);
  lay->addWidget(heading(tr("Shortcuts")));
  lay->addWidget(dim(tr("Click a shortcut and press the new keys. Backspace clears it, Esc cancels.")));
  const QList<QPair<QString, QString>> actions{
      {QStringLiteral("palette"), tr("Command palette")},
      {QStringLiteral("settings"), tr("Settings")},
      {QStringLiteral("zen"), tr("Zen mode")},
      {QStringLiteral("toggleVim"), tr("Vim mode on / off")},
      {QStringLiteral("toggleGrid"), tr("List / grid view")},
      {QStringLiteral("refresh"), tr("Refresh folder")},
      {QStringLiteral("dual"), tr("Dual pane")},
      {QStringLiteral("sidebar"), tr("Sidebar")},
      {QStringLiteral("focusSidebar"), tr("Focus the sidebar")},
      {QStringLiteral("bookmark"), tr("Bookmark")},
      {QStringLiteral("toggleTheme"), tr("Next theme")},
      {QStringLiteral("up"), tr("Parent folder")},
      {QStringLiteral("back"), tr("Back")},
      {QStringLiteral("forward"), tr("Forward")},
      {QStringLiteral("panes"), tr("Switch pane")},
      {QStringLiteral("newTab"), tr("New tab")},
      {QStringLiteral("closeTab"), tr("Close tab")},
      {QStringLiteral("reopenTab"), tr("Reopen closed tab")},
      {QStringLiteral("nextTab"), tr("Next tab")},
      {QStringLiteral("prevTab"), tr("Previous tab")},
  };
  const auto titles = std::make_shared<QHash<QString, QString>>();
  for (const auto &a : actions) {
    titles->insert(a.first, a.second);
  }

  for (const auto &a : actions) {
    const QString action = a.first;
    auto *btn = new KeyCaptureButton;
    btn->setStyleSheet(chipStyle());
    btn->setFocusPolicy(Qt::TabFocus);
    btn->setMinimumWidth(150);
    auto *reset = chip(QStringLiteral("↺"), false);
    reset->setToolTip(tr("Default: %1").arg(keymap::defaultFor(action).toString(QKeySequence::NativeText)));
    auto *note = dim(QString());
    note->setStyleSheet(QStringLiteral("color:%1;background:transparent;").arg(mango::theme::accent.name()));
    note->hide();

    const auto refresh = [btn, reset, action] {
      const QKeySequence ks = keymap::get(action);
      if (!btn->capturing()) {
        btn->setText(ks.isEmpty() ? QObject::tr("not assigned") : ks.toString(QKeySequence::NativeText));
      }
      reset->setEnabled(ks != keymap::defaultFor(action));
    };
    btn->onStopped = [refresh, note] {
      note->hide();
      refresh();
    };
    btn->onCaptured = [btn, note, action, titles](const QKeySequence &seq) -> bool {
      if (!seq.isEmpty()) {
        const QKeyCombination c = seq[0];
        const bool plain = (c.keyboardModifiers() & (Qt::ControlModifier | Qt::AltModifier | Qt::MetaModifier)) == 0 &&
                           static_cast<int>(c.key()) < 0x01000000; // a letter, a digit or a sign
        if (plain) {
          note->setText(QObject::tr("Add Ctrl or Alt: a plain letter would be taken from the file list."));
          note->show();
          return false; // keep recording
        }
        const QString other = keymap::conflict(action, seq);
        if (!other.isEmpty() && btn->pending != seq) {
          btn->pending = seq;
          note->setText(QObject::tr("Already used by “%1”. Press the same keys again to take it over.")
                            .arg(titles->value(other, other)));
          note->show();
          return false;
        }
        if (!other.isEmpty()) {
          keymap::set(other, QKeySequence()); // taken over: the other action is not assigned any more
        }
      }
      keymap::set(action, seq);
      return true;
    };
    connect(btn, &QPushButton::clicked, this, [btn] {
      if (!btn->capturing()) {
        btn->startCapture();
      }
    });
    connect(reset, &QPushButton::clicked, this, [action] { keymap::set(action, keymap::defaultFor(action)); });
    connect(keymap::notifier(), &KeymapNotifier::changed, btn, [refresh](const QString &) { refresh(); });

    auto *row = new QHBoxLayout;
    row->addWidget(new QLabel(titles->value(action)), 1);
    row->addWidget(btn);
    row->addWidget(reset);
    lay->addLayout(row);
    lay->addWidget(note);
    refresh();
  }

  lay->addSpacing(6);
  auto *resetAll = chip(tr("Reset shortcuts"), false);
  connect(resetAll, &QPushButton::clicked, this, [] { keymap::resetAll(); });
  lay->addWidget(resetAll, 0, Qt::AlignLeft);
}

void SettingsPanel::addPlugins(QVBoxLayout *lay) {
  pluginsBox_ = plain(QStringLiteral("PluginBox"));
  auto *box = new QVBoxLayout(pluginsBox_);
  box->setContentsMargins(0, 0, 0, 0);
  box->setSpacing(10);
  lay->addWidget(pluginsBox_);
  auto *buttons = new QHBoxLayout;
  auto *open = chip(tr("Open plugins folder"), false);
  auto *rescan = chip(tr("Rescan"), false);
  open->setEnabled(plugins_ != nullptr);
  rescan->setEnabled(plugins_ != nullptr);
  connect(open, &QPushButton::clicked, this, [this] { openFolder(plugins_->dir()); });
  connect(rescan, &QPushButton::clicked, this, [this] {
    plugins_->reload();
    rebuildPlugins();
  });
  buttons->addWidget(open);
  buttons->addWidget(rescan);
  buttons->addStretch(1);
  lay->addLayout(buttons);
  rebuildPlugins();
}

void SettingsPanel::rebuildPlugins() {
  auto *box = qobject_cast<QVBoxLayout *>(pluginsBox_->layout());
  while (QLayoutItem *it = box->takeAt(0)) {
    delete it->widget();
    delete it;
  }
  if (plugins_ == nullptr || plugins_->plugins().isEmpty()) {
    box->addWidget(dim(tr("No plugins found. Put them into the plugins folder.")));
    return;
  }
  for (const mango::plugins::Manifest &m : plugins_->plugins()) {
    QWidget *row = plain(QStringLiteral("PluginRow"));
    auto *h = new QHBoxLayout(row);
    h->setContentsMargins(0, 0, 0, 0);
    auto *names = new QVBoxLayout;
    names->setSpacing(1);
    QString caption = m.name.isEmpty() ? m.id : m.name;
    if (!m.version.isEmpty()) {
      caption += QStringLiteral("  ") + m.version;
    }
    names->addWidget(new QLabel(caption));
    names->addWidget(dim(m.ok() ? m.description : tr("Error: %1").arg(m.error)));
    QPushButton *sw = chip(tr("Off"), true);
    sw->setMinimumWidth(56);
    sw->setEnabled(m.ok());
    const QString id = m.id;
    const auto show = [this, sw, id] {
      const bool on = plugins_->isEnabled(id);
      sw->setChecked(on);
      sw->setText(on ? tr("On") : tr("Off"));
    };
    show();
    // clicked comes only from the user; an action plugin shows its permissions first
    connect(sw, &QPushButton::clicked, this, [this, id, show] {
      plugins_->requestToggle(id);
      show();
    });
    h->addLayout(names, 1);
    h->addWidget(sw, 0, Qt::AlignVCenter);
    box->addWidget(row);
  }
}

void SettingsPanel::addAbout(QVBoxLayout *lay) {
  auto *name = new QLabel(tr("Ebony %1").arg(QCoreApplication::applicationVersion()));
  QFont f = name->font();
  f.setBold(true);
  name->setFont(f);
  lay->addWidget(name);
  lay->addWidget(dim(tr("A keyboard-first file manager.")));
  lay->addSpacing(6);
  lay->addWidget(heading(tr("Files")));
  const QString cfg = QSettings().fileName();
  const QString themes = mango::theme::ThemeManager::instance().themesDir();
  const QString plug = plugins_ != nullptr ? plugins_->dir() : QString();
  for (const QString &p : {cfg, themes, plug}) {
    if (p.isEmpty()) {
      continue;
    }
    QLabel *l = dim(p);
    l->setTextInteractionFlags(Qt::TextSelectableByMouse);
    lay->addWidget(l);
  }
  auto *buttons = new QHBoxLayout;
  auto *c = chip(tr("Open config file"), false);
  auto *t = chip(tr("Open themes folder"), false);
  connect(c, &QPushButton::clicked, this, [cfg] { QDesktopServices::openUrl(QUrl::fromLocalFile(cfg)); });
  connect(t, &QPushButton::clicked, this, [themes] { openFolder(themes); });
  buttons->addWidget(c);
  buttons->addWidget(t);
  buttons->addStretch(1);
  lay->addLayout(buttons);

  lay->addSpacing(10);
  lay->addWidget(heading(tr("Reset")));
  lay->addWidget(dim(tr("Sets every option of the Settings card back to its default. "
                        "Bookmarks, shortcuts and plugins stay as they are.")));
  auto *reset = chip(tr("Reset settings"), false);
  connect(reset, &QPushButton::clicked, this, [reset] {
    if (!reset->property("armed").toBool()) { // the second click confirms
      reset->setProperty("armed", true);
      reset->setText(QObject::tr("Click again to reset"));
      QTimer::singleShot(4000, reset, [reset] {
        reset->setProperty("armed", false);
        reset->setText(QObject::tr("Reset settings"));
      });
      return;
    }
    reset->setProperty("armed", false);
    reset->setText(QObject::tr("Reset settings"));
    Settings::instance().reset();
  });
  lay->addWidget(reset, 0, Qt::AlignLeft);
}

// ---------- Card behaviour ----------

void SettingsPanel::dismiss() {
  if (dismissed_) {
    return;
  }
  dismissed_ = true;
  emit closed(); // the focus returns to the list at once
  mango::anim::disappear(this, [this] {
    hide();
    deleteLater();
  });
}

void SettingsPanel::reposition() {
  move(std::max(8, (host_->width() - width()) / 2), std::max(8, (host_->height() - height()) / 4));
}

bool SettingsPanel::eventFilter(QObject *o, QEvent *e) {
  if (o == host_ && e->type() == QEvent::Resize) {
    reposition();
  }
  if (!dismissed_ && (e->type() == QEvent::KeyPress || e->type() == QEvent::ShortcutOverride)) {
    QWidget *fw = QApplication::focusWidget();
    if (fw != nullptr && o == fw && (fw == this || isAncestorOf(fw))) {
      auto *ke = static_cast<QKeyEvent *>(e);
      // While a shortcut is being recorded every key belongs to the button: none of them is a shortcut.
      if (auto *cap = dynamic_cast<KeyCaptureButton *>(fw); cap != nullptr && cap->capturing()) {
        if (e->type() == QEvent::ShortcutOverride) {
          e->accept();
          return true;
        }
        return false;
      }
      // The line edit inside a spin box has the focus; the control is the spin box.
      QWidget *target = qobject_cast<QAbstractSpinBox *>(fw->parentWidget()) != nullptr ? fw->parentWidget() : fw;
      if ((ke->modifiers() & (Qt::ControlModifier | Qt::AltModifier | Qt::MetaModifier)) == 0) {
        if (e->type() == QEvent::ShortcutOverride) {
          // Tab and the arrows may be global shortcuts of the window: here they belong to the card.
          switch (ke->key()) {
          case Qt::Key_Tab:
          case Qt::Key_Backtab:
          case Qt::Key_Up:
          case Qt::Key_Down:
          case Qt::Key_Left:
          case Qt::Key_Right:
          case Qt::Key_Return:
          case Qt::Key_Enter:
            e->accept();
            return true;
          default:
            break;
          }
        } else if (handleKey(ke, target)) {
          return true;
        }
      }
    }
  }
  return QFrame::eventFilter(o, e);
}

void SettingsPanel::keyPressEvent(QKeyEvent *e) {
  if (e->key() == Qt::Key_Escape) {
    dismiss();
    return;
  }
  QFrame::keyPressEvent(e);
}
// ---------- Keyboard ----------

// The controls of the open page, in the order of the page: buttons, number and text fields.
QList<QWidget *> SettingsPanel::controls() const {
  QList<QWidget *> out;
  auto *sa = qobject_cast<QScrollArea *>(stack_ != nullptr ? stack_->currentWidget() : nullptr);
  if (sa == nullptr || sa->widget() == nullptr) {
    return out;
  }
  const QList<QWidget *> all = sa->widget()->findChildren<QWidget *>();
  for (QWidget *w : all) {
    const bool control = qobject_cast<QAbstractButton *>(w) != nullptr || qobject_cast<QLineEdit *>(w) != nullptr ||
                         qobject_cast<QAbstractSpinBox *>(w) != nullptr;
    if (!control || qobject_cast<QAbstractSpinBox *>(w->parentWidget()) != nullptr) {
      continue; // not a control, or the line edit inside a spin box
    }
    static const bool trace = qEnvironmentVariableIntValue("EBONY_TRACE_KEYS") > 0;
    if (trace && (w->focusPolicy() == Qt::NoFocus || !w->isEnabled() || !w->isVisibleTo(sa->widget()))) {
      const auto *b = qobject_cast<QAbstractButton *>(w);
      qInfo().noquote() << "[keys] skipped" << w->metaObject()->className() << (b != nullptr ? b->text() : QString())
                        << "focusPolicy" << static_cast<int>(w->focusPolicy()) << "enabled" << w->isEnabled()
                        << "visible" << w->isVisibleTo(sa->widget());
    }
    if (qobject_cast<QAbstractButton *>(w) != nullptr && w->focusPolicy() == Qt::NoFocus) {
      w->setFocusPolicy(Qt::TabFocus); // every button of the page can be reached from the keyboard
    }
    if (!w->isEnabled() || !w->isVisibleTo(sa->widget())) {
      continue;
    }
    if (qobject_cast<QAbstractSpinBox *>(w->parentWidget()) != nullptr) {
      continue; // the line edit inside a spin box
    }
    out << w;
  }
  // Reading order of the page, row by row and left to right (the order of the children is not the order on screen).
  QWidget *page = sa->widget();
  const auto key = [page](QWidget *w) {
    const QPoint c = w->mapTo(page, w->rect().center());
    return std::make_pair(qRound(c.y() / 6.0), c.x());
  };
  std::sort(out.begin(), out.end(), [&key](QWidget *a, QWidget *b) { return key(a) < key(b); });
  return out;
}

void SettingsPanel::selectPage(int i) {
  if (navButtons_.isEmpty()) {
    return;
  }
  i = std::clamp(i, 0, static_cast<int>(navButtons_.size()) - 1);
  navButtons_[i]->click(); // the same as a click of the mouse: the page is shown and remembered
  navButtons_[i]->setFocus(Qt::TabFocusReason);
}

void SettingsPanel::focusNav() {
  const int i = stack_ != nullptr ? stack_->currentIndex() : 0;
  if (i >= 0 && i < navButtons_.size()) {
    navButtons_[i]->setFocus(Qt::TabFocusReason);
  }
}

void SettingsPanel::focusControl(QWidget *w) {
  w->setFocus(Qt::TabFocusReason);
  if (auto *sa = qobject_cast<QScrollArea *>(stack_->currentWidget())) {
    sa->ensureWidgetVisible(w, 0, 40);
  }
}

void SettingsPanel::focusContent() {
  const QList<QWidget *> list = controls();
  if (!list.isEmpty()) {
    focusControl(list.first());
  }
}

bool SettingsPanel::handleKey(QKeyEvent *ke, QWidget *fw) {
  const int key = ke->key();
  const bool arrow = key == Qt::Key_Up || key == Qt::Key_Down || key == Qt::Key_Left || key == Qt::Key_Right ||
                     key == Qt::Key_Tab || key == Qt::Key_Backtab;
  if (fw == this) { // the card itself has the focus (a click on its empty part)
    if (arrow) {
      focusNav();
      return true;
    }
    return false;
  }

  // The page list: the arrows change the page.
  const int navIdx = navButtons_.indexOf(qobject_cast<QPushButton *>(fw));
  if (navIdx >= 0) {
    switch (key) {
    case Qt::Key_Up:
      selectPage(navIdx - 1);
      return true;
    case Qt::Key_Down:
      selectPage(navIdx + 1);
      return true;
    case Qt::Key_Right:
    case Qt::Key_Return:
    case Qt::Key_Enter:
    case Qt::Key_Tab:
      focusContent();
      return true;
    case Qt::Key_Left:
    case Qt::Key_Backtab:
      return true;
    default:
      return false;
    }
  }

  // The controls of the page.
  const QList<QWidget *> list = controls();
  const int idx = static_cast<int>(list.indexOf(fw));
  if (idx < 0) {
    return false;
  }
  const bool spin = qobject_cast<QAbstractSpinBox *>(fw) != nullptr; // Up / Down change its value
  const bool textual = spin || qobject_cast<QLineEdit *>(fw) != nullptr; // Left / Right move its cursor
  const int n = static_cast<int>(list.size());
  static const bool trace = qEnvironmentVariableIntValue("EBONY_TRACE_KEYS") > 0;
  if (trace) {
    auto *sa = qobject_cast<QScrollArea *>(stack_->currentWidget());
    QStringList rows;
    for (QWidget *w : list) {
      const QPoint c = w->mapTo(sa->widget(), w->rect().center());
      const auto *b = qobject_cast<QAbstractButton *>(w);
      rows << QStringLiteral("%1(%2,%3)")
                  .arg(b != nullptr ? b->text() : QString::fromLatin1(w->metaObject()->className()))
                  .arg(c.x())
                  .arg(c.y());
    }
    qInfo().noquote() << "[keys] key" << key << "current" << idx << "of" << n << ":" << rows.join(QStringLiteral("  "));
  }

  // The nearest control in the same row of the page (the variants of a choice), or nothing.
  const auto sideNeighbor = [&](int dir) -> QWidget * {
    auto *sa = qobject_cast<QScrollArea *>(stack_->currentWidget());
    QWidget *page = sa->widget();
    const QPoint c = fw->mapTo(page, fw->rect().center());
    QWidget *best = nullptr;
    int bestDx = 1 << 30;
    for (QWidget *w : list) {
      if (w == fw) {
        continue;
      }
      const QPoint p = w->mapTo(page, w->rect().center());
      if (std::abs(p.y() - c.y()) > fw->height() / 2) {
        continue;
      }
      const int dx = (p.x() - c.x()) * dir;
      if (dx > 0 && dx < bestDx) {
        best = w;
        bestDx = dx;
      }
    }
    return best;
  };

  // The control in the nearest row above / below; in that row the one that is closest horizontally.
  const auto rowNeighbor = [&](int dir) -> QWidget * {
    auto *sa = qobject_cast<QScrollArea *>(stack_->currentWidget());
    QWidget *page = sa->widget();
    const QPoint c = fw->mapTo(page, fw->rect().center());
    QWidget *best = nullptr;
    int bestDy = 1 << 30;
    int bestDx = 1 << 30;
    for (QWidget *w : list) {
      if (w == fw) {
        continue;
      }
      const QPoint p = w->mapTo(page, w->rect().center());
      const int dy = (p.y() - c.y()) * dir;
      if (dy <= fw->height() / 2) {
        continue; // the same row or the other side
      }
      const int dx = std::abs(p.x() - c.x());
      if (dy < bestDy - 4 || (std::abs(dy - bestDy) <= 4 && dx < bestDx)) {
        best = w;
        bestDy = dy;
        bestDx = dx;
      }
    }
    return best;
  };

  switch (key) {
  case Qt::Key_Tab:
    if (idx + 1 < n) {
      focusControl(list[idx + 1]);
    } else {
      focusNav();
    }
    return true;
  case Qt::Key_Backtab:
    if (idx > 0) {
      focusControl(list[idx - 1]);
    } else {
      focusNav();
    }
    return true;
  case Qt::Key_Down:
  case Qt::Key_Up: {
    if (spin) {
      return false;
    }
    if (QWidget *next = rowNeighbor(key == Qt::Key_Down ? 1 : -1)) {
      focusControl(next);
    }
    return true;
  }
  case Qt::Key_Left:
  case Qt::Key_Right: {
    if (textual) {
      return false;
    }
    QWidget *next = sideNeighbor(key == Qt::Key_Right ? 1 : -1);
    if (next != nullptr) {
      focusControl(next);
    } else if (key == Qt::Key_Left) {
      focusNav();
    }
    return true;
  }
  case Qt::Key_Return:
  case Qt::Key_Enter:
    if (auto *b = qobject_cast<QAbstractButton *>(fw)) {
      b->click();
      return true;
    }
    return false;
  default:
    return false;
  }
}
