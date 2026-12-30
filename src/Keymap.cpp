#include "Keymap.hpp"
#include <QHash>
#include <QList>
#include <QPair>
#include <QSettings>

namespace {
using Entry = QPair<QString, QString>;

// Значения по умолчанию выбраны так, чтобы не пересекаться с типичными привязками
// тайлинговых WM (Alt+стрелки, Ctrl+стрелки и Ctrl+цифры часто заняты переключением окон/тегов).
const QList<Entry> &defaults() {
  static const QList<Entry> d = {
      {QStringLiteral("palette"), QStringLiteral("Ctrl+K")},
      {QStringLiteral("dual"), QStringLiteral("Ctrl+\\")},
{QStringLiteral("toggleVim"), QStringLiteral("Ctrl+Home")},
      {QStringLiteral("sidebar"), QStringLiteral("Ctrl+B")},
{QStringLiteral("focusSidebar"), QStringLiteral("Ctrl+Shift+B")},
      {QStringLiteral("bookmark"), QStringLiteral("Ctrl+D")},
      {QStringLiteral("toggleTheme"), QStringLiteral("Ctrl+Shift+L")},
      {QStringLiteral("up"), QStringLiteral("Ctrl+Up")},
      {QStringLiteral("back"), QStringLiteral("Shift+Left")},
      {QStringLiteral("forward"), QStringLiteral("Shift+Right")},
      {QStringLiteral("panes"), QStringLiteral("Tab")},
      {QStringLiteral("newTab"), QStringLiteral("Ctrl+T")},
      {QStringLiteral("closeTab"), QStringLiteral("Ctrl+W")},
      {QStringLiteral("reopenTab"), QStringLiteral("Ctrl+Shift+T")},
      {QStringLiteral("nextTab"), QStringLiteral("Ctrl+Tab")},
      {QStringLiteral("prevTab"), QStringLiteral("Ctrl+Shift+Tab")},
      {QStringLiteral("nextTabAlt"), QStringLiteral("Ctrl+PgDown")},
      {QStringLiteral("prevTabAlt"), QStringLiteral("Ctrl+PgUp")},
      {QStringLiteral("tab1"), QStringLiteral("Ctrl+Shift+1")},
      {QStringLiteral("tab2"), QStringLiteral("Ctrl+Shift+2")},
      {QStringLiteral("tab3"), QStringLiteral("Ctrl+Shift+3")},
      {QStringLiteral("tab4"), QStringLiteral("Ctrl+Shift+4")},
      {QStringLiteral("tab5"), QStringLiteral("Ctrl+Shift+5")},
      {QStringLiteral("tab6"), QStringLiteral("Ctrl+Shift+6")},
      {QStringLiteral("tab7"), QStringLiteral("Ctrl+Shift+7")},
      {QStringLiteral("tab8"), QStringLiteral("Ctrl+Shift+8")},
      {QStringLiteral("tab9"), QStringLiteral("Ctrl+Shift+9")},
      {QStringLiteral("settings"), QStringLiteral("Ctrl+,")},
      {QStringLiteral("zen"), QStringLiteral("Ctrl+.")},
      {QStringLiteral("toggleGrid"), QStringLiteral("Ctrl+Shift+G")},
      {QStringLiteral("refresh"), QStringLiteral("F5")},
  };
  return d;
}

// Прежние значения по умолчанию, которые заменены: конфиг, где ещё лежит старое значение
// (его когда-то дописали автоматически), получает новое. Свои привязки пользователя не трогаем.
struct Moved {
  QString action, oldValue, newValue;
};
const QList<Moved> &moved() {
  static const QList<Moved> m = {
      {QStringLiteral("back"), QStringLiteral("Ctrl+["), QStringLiteral("Shift+Left")},
      {QStringLiteral("forward"), QStringLiteral("Ctrl+]"), QStringLiteral("Shift+Right")},
  };
  return m;
}

QHash<QString, QString> load() {
  QSettings s;
  s.beginGroup(QStringLiteral("keys"));
  for (const Moved &m : moved()) {
    if (s.value(m.action).toString() == m.oldValue) {
      s.setValue(m.action, m.newValue);
    }
  }
  QHash<QString, QString> map;
  for (const Entry &e : defaults()) {
    if (!s.contains(e.first)) {
      s.setValue(e.first, e.second); // дописываем отсутствующее: файл становится «шпаргалкой»
    }
    map.insert(e.first, s.value(e.first).toString());
  }
  s.endGroup();
  return map;
}

QHash<QString, QString> &cache() {
  static QHash<QString, QString> c = load(); // read once per launch; the Settings card changes it through set()
  return c;
}

QString defaultText(const QString &action) {
  for (const Entry &e : defaults()) {
    if (e.first == action) {
      return e.second;
    }
  }
  return QString();
}
} // namespace

namespace keymap {
KeymapNotifier *notifier() {
  static KeymapNotifier n;
  return &n;
}

QKeySequence get(const QString &action) {
  return QKeySequence::fromString(cache().value(action), QKeySequence::PortableText);
}

QString hint(const QString &action) { return cache().value(action); }

QKeySequence defaultFor(const QString &action) {
  return QKeySequence::fromString(defaultText(action), QKeySequence::PortableText);
}

void set(const QString &action, const QKeySequence &seq) {
  const QString text = seq.toString(QKeySequence::PortableText);
  if (cache().value(action) == text) {
    return;
  }
  cache().insert(action, text);
  QSettings s;
  s.beginGroup(QStringLiteral("keys"));
  s.setValue(action, text); // an empty value = not assigned, it is not replaced by the default again
  s.endGroup();
  emit notifier()->changed(action);
}

void resetAll() {
  for (const Entry &e : defaults()) {
    set(e.first, QKeySequence::fromString(e.second, QKeySequence::PortableText));
  }
}

QString conflict(const QString &action, const QKeySequence &seq) {
  if (seq.isEmpty()) {
    return QString();
  }
  const auto &c = cache();
  for (auto it = c.constBegin(); it != c.constEnd(); ++it) {
    if (it.key() != action && QKeySequence::fromString(it.value(), QKeySequence::PortableText) == seq) {
      return it.key();
    }
  }
  return QString();
}
} // namespace keymap
