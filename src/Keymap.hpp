#pragma once
#include <QKeySequence>
#include <QObject>
#include <QString>

// Tells the window that a shortcut was changed (from the Settings card): the window follows at once.
class KeymapNotifier : public QObject {
  Q_OBJECT
public:
  using QObject::QObject;
signals:
  void changed(const QString &action);
};

// Привязки клавиш уровня окна. Хранятся в ~/.config/ebony/ebony.conf, секция [keys].
// При первом запуске недостающие действия дописываются со значениями по умолчанию,
// поэтому файл сразу содержит полный список для редактирования.
namespace keymap {
QKeySequence get(const QString &action); // пустая последовательность = не назначено
QString hint(const QString &action);     // текст для подсказок в палитре команд
QKeySequence defaultFor(const QString &action);
void set(const QString &action, const QKeySequence &seq); // saved at once; an empty sequence = not assigned
void resetAll();
QString conflict(const QString &action, const QKeySequence &seq); // another action with this shortcut, or empty
KeymapNotifier *notifier();
} // namespace keymap
