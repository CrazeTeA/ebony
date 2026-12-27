#pragma once
#include <QList>
#include <QPair>
#include <QPixmap>
#include <QRect>
#include <QString>

class QFileInfo;
class QPainter;

namespace mango::icons {
enum class Kind {
  Folder, File, Text, Code, Image, Archive, Audio, Video, Config,
  Home, Documents, Downloads, Pictures, Music, Videos, Root, Trash, Program
};

// Тип иконки по расширению (suffix в нижнем регистре). Без обращения к диску.
Kind kindForSuffix(const QString &lowerSuffix);

// Like kindForSuffix, but a file with the execute bit and a name of a program (no suffix, or sh py appimage ...)
// is a Program. Reads no file: only what the QFileInfo already knows.
Kind kindForFile(const QFileInfo &fi);

// Векторная отрисовка в квадрат r (обычно 16x16).
void paint(QPainter *p, Kind kind, const QRect &r);

// Icon themes installed in the system: (id, name), sorted by name.
QList<QPair<QString, QString>> systemThemes();

// A strip of five sample icons for the choice lists. token: "style:theme", "style:color", "style:mono" (built-in
// icons) or "theme:<id>" (an icon theme of the system).
QPixmap sampleStrip(const QString &token, int size, qreal dpr);
} // namespace mango::icons