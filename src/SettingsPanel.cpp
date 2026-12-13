#include "SettingsPanel.hpp"
#include "CloseButton.hpp"
#include "Keymap.hpp"
#include "Plugins.hpp"
#include "Settings.hpp"
#include "Theme.hpp"
#include <QAbstractButton>
#include <QDebug>
#include <QAbstractSpinBox>
#include <QApplication>
#include <QButtonGroup>
#include <QCoreApplication>
#include <QDesktopServices>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QPainter>
#include <QPushButton>
#include <QScrollArea>
#include <QSettings>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QStackedWidget>
#include <QTimer>
#include <QUrl>
#include <QVBoxLayout>
#include <algorithm>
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
  lay->setContentsMargins(0, 4, 8, 4);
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
    addRow(lay, o);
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
  lay->addWidget(dim(tr("Change them in the [keys] section of the config file (see the About page).")));
  const QList<QPair<QString, QString>> actions{
      {QStringLiteral("palette"), tr("Command palette")},
      {QStringLiteral("settings"), tr("Settings")},
      {QStringLiteral("toggleVim"), tr("Vim mode on / off")},
      {QStringLiteral("dual"), tr("Dual pane")},
      {QStringLiteral("sidebar"), tr("Sidebar")},
      {QStringLiteral("focusSidebar"), tr("Focus the sidebar")},
      {QStringLiteral("bookmark"), tr("Bookmark this folder")},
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
  for (const auto &a : actions) {
    auto *row = new QHBoxLayout;
    const QKeySequence ks = keymap::get(a.first);
    auto *key = new QLabel(ks.isEmpty() ? tr("not assigned") : ks.toString(QKeySequence::NativeText));
    key->setStyleSheet(QStringLiteral("color:%1;background:transparent;").arg(mango::theme::accent.name()));
    row->addWidget(new QLabel(a.second), 1);
    row->addWidget(key);
    lay->addLayout(row);
  }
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
