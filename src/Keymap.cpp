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

const QHash<QString, QString> &cache() {
  static const QHash<QString, QString> c = load(); // читаем один раз за запуск
  return c;
}
} // namespace

namespace keymap {
QKeySequence get(const QString &action) {
  return QKeySequence::fromString(cache().value(action), QKeySequence::PortableText);
}

QString hint(const QString &action) { return cache().value(action); }
} // namespace keymap