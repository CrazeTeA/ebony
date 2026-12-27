#include "Settings.hpp"
#include <QFileInfo>
#include <QFileSystemWatcher>
#include <QTimer>
#include <QSettings>
#include <algorithm>

namespace settings {
namespace {
Option make(const QString &key, const QString &page, const QString &section, const QString &title,
            const QString &hint, Type type, const QVariant &def) {
  Option o;
  o.key = key;
  o.page = page;
  o.section = section;
  o.title = title;
  o.hint = hint;
  o.type = type;
  o.def = def;
  return o;
}

Option flag(const QString &key, const QString &page, const QString &section, const QString &title,
            const QString &hint, bool def) {
  return make(key, page, section, title, hint, Type::Bool, def);
}

Option choice(const QString &key, const QString &page, const QString &section, const QString &title,
              const QString &hint, const QString &def, const QStringList &values, const QStringList &labels) {
  Option o = make(key, page, section, title, hint, Type::Choice, def);
  o.values = values;
  o.labels = labels;
  return o;
}

Option number(const QString &key, const QString &page, const QString &section, const QString &title,
              const QString &hint, int def, int min, int max, const QString &suffix) {
  Option o = make(key, page, section, title, hint, Type::Int, def);
  o.min = min;
  o.max = max;
  o.suffix = suffix;
  return o;
}

Option text(const QString &key, const QString &page, const QString &section, const QString &title,
            const QString &hint, const QString &def, const QString &placeholder) {
  Option o = make(key, page, section, title, hint, Type::Text, def);
  o.placeholder = placeholder;
  return o;
}

// A text option that is chosen from the list of the installed fonts; the placeholder is the first item of the list.
Option fontPicker(const QString &key, const QString &page, const QString &section, const QString &title,
                  const QString &hint, const QString &def, const QString &placeholder) {
  Option o = text(key, page, section, title, hint, def, placeholder);
  o.fontPicker = true;
  return o;
}

Option needs(Option o, const QString &key) {
  o.dependsOn = key;
  return o;
}

QString P(const char *id) { return QString::fromLatin1(id); }
} // namespace

const QList<Option> &all() {
  static const QList<Option> list = {
      // ---- General ----
    choice(QStringLiteral("ui/language"), P("general"), QObject::tr("Language"), QObject::tr("Interface language"),
       QObject::tr("Takes effect after a restart."), QStringLiteral("auto"),
       {QStringLiteral("auto"), QStringLiteral("en"), QStringLiteral("ru"), QStringLiteral("uk"),
        QStringLiteral("de")},
       {QObject::tr("System"), QStringLiteral("English"), QStringLiteral("Русский"), QStringLiteral("Українська"),
        QStringLiteral("Deutsch")}),
      flag(QStringLiteral("startup/reuse"), P("general"), QObject::tr("Startup"), QObject::tr("Reuse the running window"),
           QObject::tr("Folders opened from other programs go to the window that is already open. "
                 "ebony --new-instance always opens a new one."),
           true),
      text(QStringLiteral("terminal"), P("general"), QObject::tr("Terminal"), QObject::tr("Terminal command"),
           QObject::tr("Used by F4 and \"Open terminal here\". Empty: TERMINAL or the first installed terminal."),
           QString(), QObject::tr("for example: kitty --directory %d")),
      number(QStringLiteral("nav/historyLimit"), P("general"), QObject::tr("Navigation"), QObject::tr("Back / forward history"),
             QObject::tr("How many folders each tab remembers."), 200, 10, 1000, QObject::tr(" folders")),
      number(QStringLiteral("nav/recentsLimit"), P("general"), QObject::tr("Navigation"), QObject::tr("Recent folders"),
             QObject::tr("How many recent folders the command palette offers."), 20, 0, 100, QObject::tr(" folders")),
      number(QStringLiteral("drives/interval"), P("general"), QObject::tr("Navigation"), QObject::tr("Check for new drives"),
             QObject::tr("How often the sidebar looks for mounted and removed drives."), 4, 1, 60, QObject::tr(" s")),
      // ---- Appearance ----
      flag(QStringLiteral("view/grid"), P("appearance"), QObject::tr("Layout"), QObject::tr("Grid view"),
           QObject::tr("Icons instead of the list."), false),
      choice(QStringLiteral("view/iconSize"), P("appearance"), QObject::tr("Layout"), QObject::tr("Icon size"),
             QObject::tr("Size of the icons in the list and in the icon view."), QStringLiteral("medium"),
             {QStringLiteral("small"), QStringLiteral("medium"), QStringLiteral("large")},
             {QObject::tr("Small"), QObject::tr("Medium"), QObject::tr("Large")}),
      choice(QStringLiteral("view/listStyle"), P("appearance"), QObject::tr("Layout"), QObject::tr("List columns"),
             QObject::tr("Details show size and date next to the name."), QStringLiteral("details"),
             {QStringLiteral("details"), QStringLiteral("names")},
             {QObject::tr("Details"), QObject::tr("Names only")}),
      flag(QStringLiteral("view/thumbnails"), P("appearance"), QObject::tr("Layout"), QObject::tr("Thumbnails"),
           QObject::tr("Pictures are shown as small previews in the icon view."), true),
      flag(QStringLiteral("view/zen"), P("appearance"), QObject::tr("Layout"), QObject::tr("Zen mode"),
           QObject::tr("The sidebar, tabs and address bar are hidden; they appear when the mouse touches the left or top edge of the window. The preview and the status bar stay."),
           false),
      flag(QStringLiteral("view/preview"), P("appearance"), QObject::tr("Layout"), QObject::tr("Preview panel"),
           QObject::tr("It hides itself in narrow windows."), true),
      choice(QStringLiteral("appearance/iconStyle"), P("appearance"), QObject::tr("Text and icons"), QObject::tr("Icons"),
             QObject::tr("Icons of the file lists: built-in ones or an icon theme of the system."), QStringLiteral("theme"),
             {QStringLiteral("theme"), QStringLiteral("color"), QStringLiteral("mono"), QStringLiteral("dots")},
             {QObject::tr("Theme"), QObject::tr("Color"), QObject::tr("Mono"), QObject::tr("Dots")}),
      // The icon theme of the system ("" = the built-in icons). It is chosen together with the icon style in one list,
      // so it has no page of its own; it is here for the default and for Reset.
      text(QStringLiteral("appearance/iconTheme"), P("hidden"), QString(), QString(), QString(), QString(), QString()),
      fontPicker(QStringLiteral("appearance/fontFamily"), P("appearance"), QObject::tr("Text and icons"),
                 QObject::tr("Font"), QObject::tr("Any font installed in the system."), QString(),
                 QObject::tr("Font of the theme")),
      choice(QStringLiteral("appearance/fontSize"), P("appearance"), QObject::tr("Text and icons"),
             QObject::tr("Font size"), QObject::tr("In pixels. Theme: as the theme says."), QStringLiteral("theme"),
             {QStringLiteral("theme"), QStringLiteral("11"), QStringLiteral("12"), QStringLiteral("13"),
              QStringLiteral("14"), QStringLiteral("15"), QStringLiteral("16"), QStringLiteral("18")},
             {QObject::tr("Theme"), QStringLiteral("11 px"), QStringLiteral("12 px"), QStringLiteral("13 px"),
              QStringLiteral("14 px"), QStringLiteral("15 px"), QStringLiteral("16 px"), QStringLiteral("18 px")}),

    // ---- Animation ----
    flag(QStringLiteral("anim/enabled"), P("animation"), QObject::tr("General"), QObject::tr("Animations"),
         QObject::tr("Master switch. Off: everything appears at once."), true),
    choice(QStringLiteral("anim/speed"), P("animation"), QObject::tr("General"), QObject::tr("Speed"), QString(),
           QStringLiteral("normal"), {QStringLiteral("fast"), QStringLiteral("normal"), QStringLiteral("slow")},
           {QObject::tr("Fast"), QObject::tr("Normal"), QObject::tr("Slow")}),
    flag(QStringLiteral("anim/cards"), P("animation"), QObject::tr("Cards"), QObject::tr("Animate cards"),
         QObject::tr("Settings, compress and other cards fade in and out."), true),
    choice(QStringLiteral("anim/cardStyle"), P("animation"), QObject::tr("Cards"), QObject::tr("Card style"), QString(),
           QStringLiteral("slide"), {QStringLiteral("slide"), QStringLiteral("fade")},
           {QObject::tr("Fade and rise"), QObject::tr("Fade")}),
    flag(QStringLiteral("appearance/themeAnimation"), P("animation"), QObject::tr("Theme"),
         QObject::tr("Animate theme changes"), QObject::tr("The old look is wiped away by the new one."), true),
      flag(QStringLiteral("view/sidebar"), P("appearance"), QObject::tr("Sidebar"), QObject::tr("Show the sidebar"),
           QObject::tr("Ctrl+B also shows or hides it."), true),
      needs(flag(QStringLiteral("sidebar/places"), P("appearance"), QObject::tr("Sidebar"), QObject::tr("Places"),
                 QObject::tr("Home, Documents, Downloads, Pictures, Music and Videos."), true),
            QStringLiteral("view/sidebar")),
      needs(flag(QStringLiteral("sidebar/bookmarks"), P("appearance"), QObject::tr("Sidebar"), QObject::tr("Bookmarks"),
                 QObject::tr("The folders you bookmarked."), true),
            QStringLiteral("view/sidebar")),
      needs(flag(QStringLiteral("sidebar/tags"), P("appearance"), QObject::tr("Sidebar"), QObject::tr("Tags"),
                 QObject::tr("Colored tags and the filter by tag."), true),
            QStringLiteral("view/sidebar")),
      needs(flag(QStringLiteral("sidebar/drives"), P("appearance"), QObject::tr("Sidebar"), QObject::tr("Drives"),
                 QObject::tr("Mounted disks and other drives."), true),
            QStringLiteral("view/sidebar")),
      needs(flag(QStringLiteral("sidebar/system"), P("appearance"), QObject::tr("Sidebar"),
                 QObject::tr("System and trash"), QObject::tr("The root, /etc and the trash."), true),
            QStringLiteral("view/sidebar")),
      flag(QStringLiteral("appearance/followSystem"), P("appearance"), QObject::tr("System theme"),
         QObject::tr("Follow the system theme"),
         QObject::tr("Switches between the two themes below when the system goes light or dark."), false),
      text(QStringLiteral("appearance/themeLight"), P("appearance"), QObject::tr("System theme"),
           QObject::tr("Light theme"), QObject::tr("Name of the theme used when the system is light."),
           QStringLiteral("Ivory"), QStringLiteral("Ivory")),
      text(QStringLiteral("appearance/themeDark"), P("appearance"), QObject::tr("System theme"),
           QObject::tr("Dark theme"), QObject::tr("Name of the theme used when the system is dark."),
           QStringLiteral("Ebony"), QStringLiteral("Ebony")),
      flag(QStringLiteral("anim/zen"), P("animation"), QObject::tr("Zen mode"), QObject::tr("Animate zen mode"),
           QObject::tr("The sidebar slides in from the left, the tabs and the address bar slide down."), true),
      // ---- Files ----
      flag(QStringLiteral("files/showHidden"), P("files"), QObject::tr("List"), QObject::tr("Show hidden files"),
           QObject::tr("Files and folders whose names start with a dot."), true),
      flag(QStringLiteral("files/gitStatus"), P("files"), QObject::tr("List"), QObject::tr("Git status"),
           QObject::tr("Marks of changed files and the branch name in git folders."), true),
      flag(QStringLiteral("files/singleClick"), P("files"), QObject::tr("List"), QObject::tr("Open with a single click"),
           QObject::tr("A click opens a file or a folder. Ctrl or Shift + click selects."), false),
      choice(QStringLiteral("files/dateFormat"), P("files"), QObject::tr("List"), QObject::tr("Date format"), QString(),
             QStringLiteral("dd.MM.yyyy HH:mm"),
             {QStringLiteral("dd.MM.yyyy HH:mm"), QStringLiteral("yyyy-MM-dd HH:mm"),
              QStringLiteral("MM/dd/yyyy hh:mm AP"), QStringLiteral("system")},
             {QStringLiteral("31.12.2026 18:30"), QStringLiteral("2026-12-31 18:30"),
              QStringLiteral("12/31/2026 06:30 PM"), QObject::tr("System")}),
      choice(QStringLiteral("files/permissions"), P("files"), QObject::tr("List"), QObject::tr("Permissions"),
             QObject::tr("Access rights of a file (rwxr-xr-x) in the list or in the status line. "
                         "The properties card always shows them."),
             QStringLiteral("off"), {QStringLiteral("off"), QStringLiteral("list"), QStringLiteral("statusbar")},
             {QObject::tr("Nowhere"), QObject::tr("In the list"), QObject::tr("In the status line")}),
      flag(QStringLiteral("archives/openInside"), P("files"), QObject::tr("Archives"), QObject::tr("Open archives like folders"),
           QObject::tr("Enter on an archive shows its contents; otherwise the default program opens it."), true),
      choice(QStringLiteral("files/confirmTrash"), P("files"), QObject::tr("Safety"), QObject::tr("Ask before moving to the trash"),
             QObject::tr("The trash can always be restored from."), QStringLiteral("folders"),
             {QStringLiteral("folders"), QStringLiteral("always"), QStringLiteral("never")},
             {QObject::tr("Folders only"), QObject::tr("Always"), QObject::tr("Never")}),
      choice(QStringLiteral("files/conflict"), P("files"), QObject::tr("Safety"), QObject::tr("When a name is taken (paste)"),
             QObject::tr("Keep both saves the new file as \"name copy.ext\"."), QStringLiteral("ask"),
             {QStringLiteral("ask"), QStringLiteral("keepboth")}, {QObject::tr("Ask"), QObject::tr("Keep both")}),
      choice(QStringLiteral("files/openExecutable"), P("files"), QObject::tr("Safety"),
             QObject::tr("Programs (Enter, double click)"),
             QObject::tr("Run starts the file at once, Ask shows a question first, Open opens it in the application of its type."),
             QStringLiteral("run"), {QStringLiteral("run"), QStringLiteral("ask"), QStringLiteral("open")},
             {QObject::tr("Run"), QObject::tr("Ask"), QObject::tr("Open")}),
      // ---- Keyboard ----
      flag(QStringLiteral("vimMode"), P("keyboard"), QObject::tr("Vim"), QObject::tr("Vim mode"),
           QObject::tr("h j k l, gg, G, yy, dd, p, v, c (menu), x (run), r (rename), D (trash), q (quit), Space and counts like 5j."), false),
  };
  return list;
}

const Option *find(const QString &key) {
  for (const Option &o : all()) {
    if (o.key == key) {
      return &o;
    }
  }
  return nullptr;
}
} // namespace settings

Settings &Settings::instance() {
  static Settings s;
  return s;
}

QVariant Settings::value(const QString &key) const {
  const auto it = cache_.constFind(key);
  if (it != cache_.constEnd()) {
    return it.value();
  }
  using settings::Type;
  const settings::Option *o = settings::find(key);
  const QVariant def = o != nullptr ? o->def : QVariant();
  QVariant v = QSettings().value(key, def);
  if (o != nullptr) {
    switch (o->type) {
    case Type::Bool:
      v = v.toBool();
      break;
    case Type::Int:
      v = std::clamp(v.toInt(), o->min, o->max);
      break;
    case Type::Choice:
      v = o->values.contains(v.toString()) ? v.toString() : def.toString();
      break;
    case Type::Text:
      v = v.toString();
      break;
    }
  }
  cache_.insert(key, v);
  return v;
}

void Settings::set(const QString &key, const QVariant &v) {
  if (value(key) == v) {
    return;
  }
  cache_.insert(key, v);
  QSettings().setValue(key, v);
  emit changed(key);
}

void Settings::reset() {
  QSettings s;
  for (const settings::Option &o : settings::all()) {
    s.remove(o.key);
    cache_.remove(o.key);
  }
  for (const settings::Option &o : settings::all()) {
    emit changed(o.key);
  }
}
// The values that were already read are read again; whoever uses a changed one is told.
void Settings::reload() {
  QSettings().sync(); // picks up the edits made by other programs
  const QHash<QString, QVariant> old = cache_;
  cache_.clear();
  for (auto it = old.constBegin(); it != old.constEnd(); ++it) {
    if (value(it.key()) != it.value()) {
      emit changed(it.key());
    }
  }
  emit reloaded();
}

// ebony.conf is watched. Editors replace the file, so the watch is armed again after every event, and a series
// of events (write, rename, chmod) becomes one reload.
void Settings::watchFile() {
  if (watcher_ != nullptr) {
    return;
  }
  watcher_ = new QFileSystemWatcher(this);
  reloadTimer_ = new QTimer(this);
  reloadTimer_->setSingleShot(true);
  reloadTimer_->setInterval(250);
  const QString path = QSettings().fileName();
  const QString dir = QFileInfo(path).absolutePath();
  const auto arm = [this, path, dir] {
    if (QFileInfo::exists(path) && !watcher_->files().contains(path)) {
      watcher_->addPath(path);
    }
    if (!watcher_->directories().contains(dir)) {
      watcher_->addPath(dir);
    }
  };
  arm();
  connect(reloadTimer_, &QTimer::timeout, this, [this, arm] {
    arm();
    reload();
  });
  connect(watcher_, &QFileSystemWatcher::fileChanged, reloadTimer_, qOverload<>(&QTimer::start));
  connect(watcher_, &QFileSystemWatcher::directoryChanged, reloadTimer_, qOverload<>(&QTimer::start));
}
