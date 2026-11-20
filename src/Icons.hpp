#pragma once
#include <QRect>
#include <QString>

class QPainter;

namespace mango::icons {
enum class Kind {
  Folder, File, Text, Code, Image, Archive, Audio, Video, Config,
  Home, Documents, Downloads, Pictures, Music, Videos, Root, Trash
};

// Тип иконки по расширению (suffix в нижнем регистре). Без обращения к диску.
Kind kindForSuffix(const QString &lowerSuffix);

// Векторная отрисовка в квадрат r (обычно 16x16).
void paint(QPainter *p, Kind kind, const QRect &r);
} // namespace mango::icons