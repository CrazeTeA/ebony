#include "Theme.hpp"
#include <QAbstractItemView>
#include <QApplication>
#include <QDebug>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QFileSystemWatcher>
#include <QHash>
#include <QMainWindow>
#include <QPalette>
#include <QPlainTextEdit>
#include <QRegularExpression>
#include <QSettings>
#include <QStandardPaths>
#include <QTextDocument>
#include <QTimer>
#include <QWidget>
#include <algorithm>
#include <utility>

namespace mango::theme {
namespace {
bool toBool(const QString &v, bool def) {
  const QString s = v.trimmed().toLower();
  if (s == QLatin1String("true") || s == QLatin1String("1") || s == QLatin1String("yes") ||
      s == QLatin1String("on")) {
    return true;
  }
  if (s == QLatin1String("false") || s == QLatin1String("0") || s == QLatin1String("no") ||
      s == QLatin1String("off")) {
    return false;
  }
  return def;
}

// "Space Mono, JetBrains Mono" -> {"Space Mono", "JetBrains Mono"}
QStringList fontList(const QString &v) {
  QStringList out;
  for (QString s : v.split(QLatin1Char(','), Qt::SkipEmptyParts)) {
    s = s.trimmed();
    if (s.size() >= 2 && s.startsWith(QLatin1Char('"')) && s.endsWith(QLatin1Char('"'))) {
      s = s.mid(1, s.size() - 2);
    }
    if (!s.isEmpty()) {
      out << s;
    }
  }
  return out;
}

// Токен темы (bg, accent...) или обычный цвет.
QColor resolveColor(const QString &value, const QColor &def) {
  const QString s = value.trimmed().toLower();
  if (s == QLatin1String("bg")) return bg;
  if (s == QLatin1String("surface")) return surface;
  if (s == QLatin1String("elevated")) return elevated;
  if (s == QLatin1String("border")) return border;
  if (s == QLatin1String("text")) return text;
  if (s == QLatin1String("textdim")) return textDim;
  if (s == QLatin1String("accent")) return accent;
  const QColor c(value.trimmed());
  return c.isValid() ? c : def;
}

// Подставляет @переменные темы в текст [qss]. Длинные имена идут раньше коротких (@textDim до @text).
QString expandQss(QString qss, const Theme &t) {
  const std::pair<QString, QString> vars[] = {
      {QStringLiteral("@textDim"), t.textDim.name()},
      {QStringLiteral("@radiusSmall"), QString::number(t.radiusSmall)},
      {QStringLiteral("@rowHeight"), QString::number(t.rowHeight)},
      {QStringLiteral("@elevated"), t.elevated.name()},
      {QStringLiteral("@fontSize"), QString::number(t.fontSize)},
      {QStringLiteral("@surface"), t.surface.name()},
      {QStringLiteral("@accent"), t.accent.name()},
      {QStringLiteral("@border"), t.border.name()},
      {QStringLiteral("@radius"), QString::number(t.radius)},
      {QStringLiteral("@text"), t.text.name()},
      {QStringLiteral("@bg"), t.bg.name()},
  };
  for (const auto &v : vars) {
    qss.replace(v.first, v.second, Qt::CaseInsensitive);
  }
  return qss;
}

// Пример темы: создаётся при первом запуске в ~/.config/ebony/themes/Example.ebtheme.
// Подробное описание формата: docs/THEMES.md.
QString exampleTheme() {
  return QStringLiteral(R"(# Ebony theme file. Full guide: docs/THEMES.md in the repository.
# Put *.ebtheme files into ~/.config/ebony/themes/ - changes are applied live.
# Lines starting with # or ; are comments. Colors: #RRGGBB. Every key is optional.

[meta]
name   = Nord Example
author = You
base   = ebony      # ebony | ivory | nothing: values you do not set are taken from it
dark   = true       # true = dark syntax colors, false = light

[colors]
bg       = #2E3440
surface  = #3B4252
elevated = #434C5E
border   = #4C566A
text     = #ECEFF4
textDim  = #9AA5B8
accent   = #88C0D0

[metrics]
radius      = 12    # 0 = sharp corners
radiusSmall = 8
rowHeight   = 32

[fonts]
# ui      = Space Mono, JetBrains Mono, monospace   # first installed family wins
# display = NDot 57, Space Mono                      # big labels (percent, titles)
# size    = 13                                       # pixels

[syntax]
keyword  = #81A1C1
type     = #8FBCBB
string   = #A3BE8C
number   = #B48EAD
comment  = #616E88
function = #88C0D0
preproc  = #D08770
heading  = #88C0D0
variable = #EBCB8B

# Parameters of custom-drawn widgets: [widget.<name>] sections.
[widget.reveal]
# style = circle | dots | wipe      theme-switch animation
[widget.progress]
# shape = bar | dots                copy progress bar
[widget.row]
# selection = bar | fill | dot      selected row marker
[widget.icons]
# style = color | mono              file icons

# Extra Qt style sheet (everything below until the next [section] is QSS).
# Variables: @bg @surface @elevated @border @text @textDim @accent @radius @radiusSmall @rowHeight @fontSize
[qss]
QFrame#Surface[active="true"] { border:1px solid @accent; }
)");
}

// Читает .ebtheme. Недостающие значения берутся из встроенной темы (поле base или по dark).
bool loadThemeFile(const QString &path, Theme &out, QString *error) {
  QFile f(path);
  if (!f.open(QIODevice::ReadOnly | QIODevice::Text)) {
    *error = QStringLiteral("cannot open file");
    return false;
  }
  const QStringList lines = QString::fromUtf8(f.readAll()).split(QLatin1Char('\n'));

  static const QRegularExpression inlineComment(QStringLiteral("\\s+[#;].*$"));
  static const QRegularExpression sectionRe(QStringLiteral("^\\[[A-Za-z0-9_.\\- ]+\\]$"));
  QHash<QString, QString> kv;
  QString section;
  QString qss;
  for (QString raw : lines) {
    raw.remove(QLatin1Char('\r'));
    QString line = raw.trimmed();
    if (sectionRe.match(line).hasMatch()) {
      section = line.mid(1, line.size() - 2).trimmed().toLower();
      continue;
    }
    if (section == QLatin1String("qss")) { // секция [qss]: текст как есть, без разбора ключей и комментариев
      qss += raw;
      qss += QLatin1Char('\n');
      continue;
    }
    if (line.isEmpty() || line.startsWith(QLatin1Char('#')) || line.startsWith(QLatin1Char(';'))) {
      continue;
    }
    const int eq = line.indexOf(QLatin1Char('='));
    if (eq <= 0) {
      continue;
    }
    const QString key = line.left(eq).trimmed().toLower();
    QString val = line.mid(eq + 1).trimmed();
    val.remove(inlineComment); // "#111315   # комментарий" -> "#111315"
    val = val.trimmed();
    if (val.size() >= 2 && val.startsWith(QLatin1Char('"')) && val.endsWith(QLatin1Char('"'))) {
      val = val.mid(1, val.size() - 2);
    }
    kv.insert(section + QLatin1Char('.') + key, val);
  }

  const QString base = kv.value(QStringLiteral("meta.base")).toLower();
  const bool dark = toBool(kv.value(QStringLiteral("meta.dark")), base != QLatin1String("ivory"));
  Theme t = (base == QLatin1String("ivory"))     ? Theme::ivory()
            : (base == QLatin1String("ebony"))   ? Theme::ebony()
            : (base == QLatin1String("nothing")) ? Theme::nothing()
            : dark                               ? Theme::ebony()
                                                 : Theme::ivory();
  t.dark = dark;
  if (base.isEmpty() || base == QLatin1String("ebony") || base == QLatin1String("ivory")) {
    t.syntax = dark ? SyntaxPalette::dark() : SyntaxPalette::light();
  }
  t.file = path;
  t.name = kv.value(QStringLiteral("meta.name"));
  if (t.name.isEmpty()) {
    t.name = QFileInfo(path).completeBaseName();
  }
  t.author = kv.value(QStringLiteral("meta.author"));

  QStringList bad;
  const auto color = [&](const QString &key, QColor &dst) {
    if (!kv.contains(key)) {
      return;
    }
    const QColor c(kv.value(key));
    if (c.isValid()) {
      dst = c;
    } else {
      bad << key;
    }
  };
  color(QStringLiteral("colors.bg"), t.bg);
  color(QStringLiteral("colors.surface"), t.surface);
  color(QStringLiteral("colors.elevated"), t.elevated);
  color(QStringLiteral("colors.border"), t.border);
  color(QStringLiteral("colors.text"), t.text);
  color(QStringLiteral("colors.textdim"), t.textDim);
  color(QStringLiteral("colors.accent"), t.accent);
  color(QStringLiteral("syntax.keyword"), t.syntax.keyword);
  color(QStringLiteral("syntax.type"), t.syntax.type);
  color(QStringLiteral("syntax.string"), t.syntax.string);
  color(QStringLiteral("syntax.number"), t.syntax.number);
  color(QStringLiteral("syntax.comment"), t.syntax.comment);
  color(QStringLiteral("syntax.function"), t.syntax.function);
  color(QStringLiteral("syntax.preproc"), t.syntax.preproc);
  color(QStringLiteral("syntax.heading"), t.syntax.heading);
  color(QStringLiteral("syntax.variable"), t.syntax.variable);

  const auto number = [&](const QString &key, int &dst, int lo, int hi) {
    bool ok = false;
    const int v = kv.value(key).toInt(&ok);
    if (ok) {
      dst = std::clamp(v, lo, hi);
    }
  };
  number(QStringLiteral("metrics.radius"), t.radius, 0, 24);
  number(QStringLiteral("metrics.radiussmall"), t.radiusSmall, 0, 24);
  number(QStringLiteral("metrics.rowheight"), t.rowHeight, 22, 48);
  number(QStringLiteral("fonts.size"), t.fontSize, 9, 20);

  if (kv.contains(QStringLiteral("fonts.ui"))) {
    t.fontUi = fontList(kv.value(QStringLiteral("fonts.ui")));
  }
  if (kv.contains(QStringLiteral("fonts.display"))) {
    t.fontDisplay = fontList(kv.value(QStringLiteral("fonts.display")));
  }

  // [widget.<имя>] -> props["<имя>.<ключ>"]. Значения поверх параметров базовой темы.
  for (auto it = kv.constBegin(); it != kv.constEnd(); ++it) {
    if (it.key().startsWith(QLatin1String("widget."))) {
      t.props.insert(it.key().mid(7), it.value());
    }
  }
  // Старая секция [style] (первые версии формата) переводится в новые ключи.
  const auto legacy = [&](const QString &oldKey, const QString &newKey) {
    if (kv.contains(oldKey)) {
      QString v = kv.value(oldKey).toLower();
      if (v == QLatin1String("smooth")) {
        v = QStringLiteral("bar");
      }
      t.props.insert(newKey, v);
    }
  };
  legacy(QStringLiteral("style.progress"), QStringLiteral("progress.shape"));
  legacy(QStringLiteral("style.icons"), QStringLiteral("icons.style"));
  legacy(QStringLiteral("style.reveal"), QStringLiteral("reveal.style"));
  legacy(QStringLiteral("style.selection"), QStringLiteral("row.selection"));

  if (!qss.trimmed().isEmpty()) {
    t.qss = qss;
  }

  if (!bad.isEmpty()) {
    qWarning().noquote() << "ebony theme" << path << ": invalid color for" << bad.join(QLatin1String(", "));
  }
  out = t;
  return true;
}

bool sameColors(const SyntaxPalette &a, const SyntaxPalette &b) {
  return a.keyword == b.keyword && a.type == b.type && a.string == b.string && a.number == b.number &&
         a.comment == b.comment && a.function == b.function && a.preproc == b.preproc && a.heading == b.heading &&
         a.variable == b.variable;
}

bool sameTheme(const Theme &a, const Theme &b) {
  return a.name == b.name && a.file == b.file && a.dark == b.dark && a.bg == b.bg && a.surface == b.surface &&
         a.elevated == b.elevated && a.border == b.border && a.text == b.text && a.textDim == b.textDim &&
         a.accent == b.accent && a.radius == b.radius && a.radiusSmall == b.radiusSmall &&
         a.rowHeight == b.rowHeight && a.fontSize == b.fontSize && a.fontUi == b.fontUi &&
         a.fontDisplay == b.fontDisplay && a.props == b.props && a.qss == b.qss && sameColors(a.syntax, b.syntax);
}
} // namespace

// ---------- Встроенные темы ----------

Theme Theme::ebony() {
  Theme t;
  t.name = QStringLiteral("Ebony");
  t.dark = true;
  t.bg = QColor(0x11, 0x13, 0x15);
  t.surface = QColor(0x1B, 0x1F, 0x21);
  t.elevated = QColor(0x29, 0x2F, 0x31);
  t.border = QColor(0x25, 0x2B, 0x2D);
  t.text = QColor(0xE8, 0xEC, 0xEB);
  t.textDim = QColor(0x92, 0x9C, 0x9A);
  t.accent = QColor(0xA3, 0xD9, 0x77);
  t.syntax = SyntaxPalette::dark();
  return t;
}

Theme Theme::ivory() {
  Theme t;
  t.name = QStringLiteral("Ivory");
  t.dark = false;
  t.bg = QColor(0xEE, 0xEB, 0xE3);
  t.surface = QColor(0xF8, 0xF6, 0xF1);
  t.elevated = QColor(0xE4, 0xE0, 0xD6);
  t.border = QColor(0xD6, 0xD1, 0xC4);
  t.text = QColor(0x1F, 0x25, 0x23);
  t.textDim = QColor(0x6C, 0x75, 0x72);
  t.accent = QColor(0x4E, 0x8A, 0x1B);
  t.syntax = SyntaxPalette::light();
  return t;
}

// Nothing: чёрный, белый, красный. Острые углы, моноширинные и «точечные» шрифты, плоские панели,
// выделенные тонкой рамкой. Облик виджетов задаётся параметрами [widget.*] (props): точечная полоса
// копирования, контурные иконки, точка-маркер выделения, анимация смены темы из точек.
Theme Theme::nothing() {
  Theme t;
  t.name = QStringLiteral("Nothing");
  t.author = QStringLiteral("Ebony");
  t.dark = true;
  t.bg = QColor(0x00, 0x00, 0x00);
  t.surface = QColor(0x00, 0x00, 0x00); // панели отличаются только рамкой
  t.elevated = QColor(0x14, 0x14, 0x14);
  t.border = QColor(0x3A, 0x3A, 0x3A);
  t.text = QColor(0xFF, 0xFF, 0xFF);
  t.textDim = QColor(0x8C, 0x8C, 0x8C);
  t.accent = QColor(0xD7, 0x19, 0x21); // красный Nothing
  t.radius = 0;
  t.radiusSmall = 0;
  t.rowHeight = 32;
  t.fontSize = 12;
  t.fontUi = {QStringLiteral("Lettera Mono"), QStringLiteral("Space Mono"), QStringLiteral("JetBrains Mono"),
              QStringLiteral("DejaVu Sans Mono"), QStringLiteral("monospace")};
  t.fontDisplay = {QStringLiteral("NDot 57"), QStringLiteral("Ndot57"), QStringLiteral("Nothing Dot"),
                   QStringLiteral("Space Mono"), QStringLiteral("DejaVu Sans Mono")};
  t.props = QHash<QString, QString>{
      {QStringLiteral("progress.shape"), QStringLiteral("dots")},
      {QStringLiteral("progress.dotsize"), QStringLiteral("4")},
      {QStringLiteral("progress.dotgap"), QStringLiteral("3")},
      {QStringLiteral("icons.style"), QStringLiteral("mono")},
      {QStringLiteral("row.selection"), QStringLiteral("dot")},
      {QStringLiteral("row.hover"), QStringLiteral("outline")},
      {QStringLiteral("reveal.style"), QStringLiteral("dots")},
  };
  t.syntax = SyntaxPalette{QColor(0xD7, 0x19, 0x21), QColor(0xFF, 0xFF, 0xFF), QColor(0xBD, 0xBD, 0xBD),
                           QColor(0xFF, 0xFF, 0xFF), QColor(0x6B, 0x6B, 0x6B), QColor(0xF2, 0xF2, 0xF2),
                           QColor(0xFF, 0x4B, 0x52), QColor(0xFF, 0xFF, 0xFF), QColor(0xBD, 0xBD, 0xBD)};
  return t;
}

// ---------- ThemeManager ----------

ThemeManager &ThemeManager::instance() {
  static ThemeManager m;
  return m;
}

ThemeManager::ThemeManager() : QObject(nullptr), current_(Theme::ebony()) {
  themes_ = {Theme::ebony(), Theme::ivory(), Theme::nothing()};
}

QString ThemeManager::themesDir() const {
  return QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation) + QStringLiteral("/ebony/themes");
}

QStringList ThemeManager::names() const {
  QStringList n;
  for (const Theme &t : themes_) {
    n << t.name;
  }
  return n;
}

int ThemeManager::indexOf(const QString &name) const {
  for (int i = 0; i < static_cast<int>(themes_.size()); ++i) {
    if (themes_[i].name.compare(name, Qt::CaseInsensitive) == 0) {
      return i;
    }
  }
  return -1;
}

void ThemeManager::ensureExample() const {
  const QDir d(themesDir());
  if (d.exists()) {
    return; // папку уже создавали: не плодим пример, если пользователь его удалил
  }
  QDir().mkpath(d.absolutePath());
  QFile f(d.filePath(QStringLiteral("Example.ebtheme")));
  if (f.open(QIODevice::WriteOnly | QIODevice::Text)) {
    f.write(exampleTheme().toUtf8());
  }
}

void ThemeManager::init() {
  defaultFont_ = QApplication::font(); // системный шрифт: к нему возвращаемся, если у темы нет своего
  ensureExample();
  watcher_ = new QFileSystemWatcher(this);
  reloadTimer_ = new QTimer(this);
  reloadTimer_->setSingleShot(true);
  reloadTimer_->setInterval(250); // редакторы пишут файл несколькими событиями
  connect(reloadTimer_, &QTimer::timeout, this, &ThemeManager::reload);
  connect(watcher_, &QFileSystemWatcher::directoryChanged, reloadTimer_, qOverload<>(&QTimer::start));
  connect(watcher_, &QFileSystemWatcher::fileChanged, reloadTimer_, qOverload<>(&QTimer::start));

  reload();
  const QSettings s;
  const QString saved = s.value(QStringLiteral("theme/name"), QStringLiteral("Ebony")).toString();
  if (!apply(saved)) {
    apply(QStringLiteral("Ebony"));
  }
  initialized_ = true;
}

void ThemeManager::reload() {
  QList<Theme> list{Theme::ebony(), Theme::ivory(), Theme::nothing()};
  const QDir dir(themesDir());
  const QStringList files = dir.entryList({QStringLiteral("*.ebtheme")}, QDir::Files, QDir::Name | QDir::IgnoreCase);
  for (const QString &fn : files) {
    Theme t;
    QString err;
    if (!loadThemeFile(dir.filePath(fn), t, &err)) {
      qWarning().noquote() << "ebony theme" << fn << ":" << err;
      continue;
    }
    bool dup = false;
    for (const Theme &x : list) {
      dup = dup || x.name.compare(t.name, Qt::CaseInsensitive) == 0;
    }
    if (dup) {
      qWarning().noquote() << "ebony theme" << fn << ": name" << t.name << "is already taken, skipped";
      continue;
    }
    list.push_back(t);
  }
  themes_ = list;

  if (watcher_ != nullptr) {
    const QStringList watched = watcher_->files() + watcher_->directories();
    if (!watched.isEmpty()) {
      watcher_->removePaths(watched);
    }
    if (dir.exists()) {
      watcher_->addPath(dir.absolutePath());
      for (const QString &fn : files) {
        watcher_->addPath(dir.filePath(fn)); // правка файла = живое применение
      }
    }
  }

  if (initialized_) {
    const int i = indexOf(current_.name);
    if (i < 0) {
      apply(QStringLiteral("Ebony")); // файл текущей темы удалили
    } else if (!sameTheme(themes_[i], current_)) {
      applyTheme(themes_[i], false); // файл изменили: применяем без анимации
    }
  }
  emit listChanged();
}

bool ThemeManager::apply(const QString &name) {
  const int i = indexOf(name);
  if (i < 0) {
    return false;
  }
  applyTheme(themes_[i], true);
  return true;
}

void ThemeManager::applyTheme(const Theme &t, bool persist) {
  const Theme old = current_;
  current_ = t;

  bg = t.bg;
  surface = t.surface;
  elevated = t.elevated;
  border = t.border;
  text = t.text;
  textDim = t.textDim;
  accent = t.accent;
  metrics::radius = t.radius;
  metrics::radiusSmall = t.radiusSmall;
  metrics::rowHeight = t.rowHeight;
  metrics::fontSize = t.fontSize;
  displayFonts = t.fontDisplay;

  // Параметры виджетов: словарь целиком + готовые значения самых частых вариантов.
  widgetProps = t.props;
  progressStyle = prop(QStringLiteral("progress.shape")).toLower() == QLatin1String("dots") ? ProgressStyle::Dots
                                                                                              : ProgressStyle::Smooth;
  iconStyle = prop(QStringLiteral("icons.style")).toLower() == QLatin1String("mono") ? IconStyle::Mono
                                                                                       : IconStyle::Color;
  const QString rv = prop(QStringLiteral("reveal.style")).toLower();
  revealStyle = rv == QLatin1String("dots")   ? RevealStyle::Dots
                : rv == QLatin1String("wipe") ? RevealStyle::Wipe
                                              : RevealStyle::Circle;
  const QString sel = prop(QStringLiteral("row.selection")).toLower();
  selectionStyle = sel == QLatin1String("fill")  ? SelectionStyle::Fill
                   : sel == QLatin1String("dot") ? SelectionStyle::Dot
                                                 : SelectionStyle::Bar;
  themeQss = expandQss(t.qss, t);

  // Шрифт интерфейса: семейства из темы или системный. Размер задаёт QSS (font-size).
  QFont f = defaultFont_;
  if (!t.fontUi.isEmpty()) {
    f.setFamilies(t.fontUi);
  }
  QApplication::setFont(f);
  QApplication::setPalette(buildPalette());
  recolorWidgets(old, t);
  refreshSyntax();
  for (QWidget *w : QApplication::allWidgets()) {
    if (auto *v = qobject_cast<QAbstractItemView *>(w)) {
      v->doItemsLayout(); // высота строк могла измениться
    }
    w->update();
  }
  if (persist) {
    QSettings s;
    s.setValue(QStringLiteral("theme/name"), t.name);
  }
  emit changed(t.name);
}

// Виджеты со «вшитыми» при создании стилями (вкладки, кнопки, подсказки пути): подменяем старые цвета
// на новые. Двухфазная замена через метки, чтобы новый цвет одной роли не совпал со старым другой.
void ThemeManager::recolorWidgets(const Theme &from, const Theme &to) {
  const QString a[7] = {from.bg.name(),   from.surface.name(), from.elevated.name(), from.border.name(),
                        from.text.name(), from.textDim.name(), from.accent.name()};
  const QString b[7] = {to.bg.name(),   to.surface.name(), to.elevated.name(), to.border.name(),
                        to.text.name(), to.textDim.name(), to.accent.name()};
  for (QWidget *w : QApplication::allWidgets()) {
    if (qobject_cast<QMainWindow *>(w) != nullptr) {
      w->setStyleSheet(styleSheet()); // главный QSS пересобираем целиком (цвета, радиусы, шрифт, [qss])
      continue;
    }
    const QString s = w->styleSheet();
    if (s.isEmpty()) {
      continue;
    }
    QString n = s;
    for (int i = 0; i < 7; ++i) {
      n.replace(a[i], QStringLiteral("@@C%1@@").arg(i), Qt::CaseInsensitive);
    }
    for (int i = 0; i < 7; ++i) {
      n.replace(QStringLiteral("@@C%1@@").arg(i), b[i]);
    }
    if (n != s) {
      w->setStyleSheet(n);
    }
  }
}

void ThemeManager::refreshSyntax() {
  for (QWidget *w : QApplication::allWidgets()) {
    if (auto *te = qobject_cast<QPlainTextEdit *>(w)) {
      const auto hl = te->document()->findChildren<SyntaxHighlighter *>(Qt::FindDirectChildrenOnly);
      for (SyntaxHighlighter *h : hl) {
        h->setPalette(current_.syntax);
      }
    }
  }
}

// ---------- Параметры виджетов ----------

QString prop(const QString &key, const QString &def) { return widgetProps.value(key.toLower(), def); }

int propInt(const QString &key, int def) {
  bool ok = false;
  const int v = widgetProps.value(key.toLower()).toInt(&ok);
  return ok ? v : def;
}

bool propBool(const QString &key, bool def) { return toBool(widgetProps.value(key.toLower()), def); }

QColor propColor(const QString &key, const QColor &def) {
  const auto it = widgetProps.constFind(key.toLower());
  return it == widgetProps.constEnd() ? def : resolveColor(it.value(), def);
}

// ---------- QSS, палитра, шрифты, git ----------

QString styleSheet() {
  // %1 bg, %2 text, %3 surface, %4 elevated, %5 border, %6 accent,
  // %7 radius, %8 radiusSmall, %9 textDim, %10 font-size, %11 радиус ползунка
  const QString builtin = QStringLiteral(R"(
QWidget { background:%1; color:%2; font-size:%10px; }
QLabel { background:transparent; }
QMainWindow { background:%1; }
QFrame#Surface, QFrame#Preview, QListWidget#Sidebar
{ background:%3; border:1px solid %5; border-radius:%7px; }
QFrame#Surface[active="true"] { border:1px solid %6; }
QFrame#Surface QWidget, QFrame#Preview QWidget { background:transparent; }
QFrame#Surface QLineEdit, QFrame#Preview QLineEdit { background:%4; }
QListWidget#Sidebar { padding:4px; outline:0; }
QFrame#Preview QPlainTextEdit { background:transparent; border:none; padding:6px;
selection-background-color:%6; selection-color:%1; }
QFrame#Preview QListWidget { background:transparent; border:none; outline:0; }
QLabel#PreviewMessage { color:%9; }
QLabel#PreviewCaption { color:%9; padding:2px 6px; }
QTreeView, QListView { background:transparent; border:none; outline:0; }
QListView::item { padding:2px 4px; border-radius:%8px; }
QListView::item:hover { background:%4; }
QListView::item:selected { background:%4; color:%2; }

QHeaderView { background:transparent; }
QHeaderView::section { background:transparent; color:%9; border:0; padding:4px 6px; }
QLineEdit { background:%4; border:1px solid %5; border-radius:%8px; padding:6px 8px;
selection-background-color:%6; selection-color:%1; }
QLineEdit:focus { border-color:%6; }
QFrame#Overlay { background:%4; border:1px solid %5; border-radius:%7px; }
QPushButton { background:%3; color:%2; border:1px solid %5; border-radius:%8px;
padding:5px 12px; }
QPushButton:hover { border-color:%6; }
QPushButton#BannerAccept { background:%6; color:%1; border-color:%6; font-weight:600; }
QPushButton#ThemeChip { background:transparent; border:none; color:%9; padding:2px 10px; }
QPushButton#ThemeChip:hover { color:%6; }
QStatusBar { background:%1; color:%9; border-top:1px solid %5; }
QStatusBar::item { border:none; }
QToolTip { background:%4; color:%2; border:1px solid %5; padding:4px; }
QSplitter::handle { background:%1; }
QScrollBar:vertical { background:transparent; width:8px; margin:0; }
QScrollBar::handle:vertical { background:%5; border-radius:%11px; min-height:24px; }
QScrollBar::add-line:vertical, QScrollBar::sub-line:vertical { height:0; }
QScrollBar:horizontal { background:transparent; height:8px; margin:0; }
QScrollBar::handle:horizontal { background:%5; border-radius:%11px; min-width:24px; }
QScrollBar::add-line:horizontal, QScrollBar::sub-line:horizontal { width:0; }
)")
                              .arg(bg.name(), text.name(), surface.name(), elevated.name(), border.name(), accent.name())
                              .arg(metrics::radius)
                              .arg(metrics::radiusSmall)
                              .arg(textDim.name())
                              .arg(metrics::fontSize)
                              .arg(std::min(4, metrics::radiusSmall));
  // [qss] темы идёт после встроенного стиля, поэтому при равной специфичности побеждает.
  return builtin + themeQss;
}

QPalette buildPalette() {
  QPalette pal;
  pal.setColor(QPalette::Window, bg);
  pal.setColor(QPalette::WindowText, text);
  pal.setColor(QPalette::Base, surface);
  pal.setColor(QPalette::AlternateBase, elevated);
  pal.setColor(QPalette::Text, text);
  pal.setColor(QPalette::Button, elevated);
  pal.setColor(QPalette::ButtonText, text);
  pal.setColor(QPalette::Highlight, accent);
  pal.setColor(QPalette::HighlightedText, bg);
  pal.setColor(QPalette::PlaceholderText, textDim);
  pal.setColor(QPalette::ToolTipBase, elevated);
  pal.setColor(QPalette::ToolTipText, text);
  return pal;
}

QFont displayFont(const QFont &base) {
  QFont f = base;
  if (!displayFonts.isEmpty()) {
    f.setFamilies(displayFonts);
  }
  return f;
}

QColor gitColor(QChar s) {
  switch (s.unicode()) {
  case 'M': return {0xE5, 0xC0, 0x7B};
  case '?': return textDim;
  case '+':
  case 'A': return accent;
  case 'D': return {0xE0, 0x6C, 0x75};
  default: return textDim;
  }
}
} // namespace mango::theme