#pragma once
#include <functional>
#include <stop_token>
#include <QColor>
#include <QString>
#include <QStringList>

// Tags of a file: the extended attribute user.xdg.tags (names separated by commas), the one Dolphin reads too.
// The color of a tag is not part of the standard: it is kept in the settings of Ebony.
namespace mango::tags {
// The tags for painting: kept in memory for a moment, so the GUI thread (a delegate) does not ask the file system
// for every row on every frame. GUI thread only.
QStringList read(const QString &path);
// Straight from the file system. Any thread.
QStringList readNow(const QString &path);
// false if the file system has no extended attributes or the file cannot be changed.
bool write(const QString &path, const QStringList &tags);
// Trimmed, without commas; empty if the name cannot be used.
QString cleanName(const QString &name);

QColor color(const QString &tag);
void setColor(const QString &tag, const QColor &c);

// The tags offered in the menus: the ones the user made, or a starter set (Red, Orange, ... Gray).
QStringList known();
void addKnown(const QString &tag);
// Takes the tag off the list of the menus; the files that have it are not touched.
void removeKnown(const QString &tag);

// Walks the tree below `root` (not into dot folders, node_modules or symlinks) and calls `hit` for every item
// that has the tag. Runs in the calling thread; stops soon after `st` is requested.
void find(const QString &root, const QString &tag, std::stop_token st,
          const std::function<void(const QString &path, bool isDir)> &hit,
          const std::function<void(std::uint64_t scanned)> &tick = {});
} // namespace mango::tags
