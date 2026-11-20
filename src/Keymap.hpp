#pragma once
#include <QKeySequence>
#include <QString>

// Привязки клавиш уровня окна. Хранятся в ~/.config/ebony/ebony.conf, секция [keys].
// При первом запуске недостающие действия дописываются со значениями по умолчанию,
// поэтому файл сразу содержит полный список для редактирования.
namespace keymap {
QKeySequence get(const QString &action); // пустая последовательность = не назначено
QString hint(const QString &action);     // текст для подсказок в палитре команд
} // namespace keymap