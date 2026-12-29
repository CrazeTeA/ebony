#pragma once
#include <QList>
#include <QString>
#include <functional>

// Removable drives through UDisks2 on the system bus (org.freedesktop.UDisks2).
// Every call opens its own connection, so it can run in any thread; the calls block.
class QObject;

namespace mango::udisks {
struct Volume {
  QString object;     // D-Bus path of the block device (partition with a file system)
  QString label;
  QString device;     // /dev/sdb1
  QString mountPoint; // empty when it is not mounted
  QString drive;      // D-Bus path of the drive
  bool canPowerOff = false;
};

// File systems on removable drives, mounted or not. Empty if UDisks2 is not running.
QList<Volume> removableVolumes();

// Mounts the volume. Gives the mount point, or an empty string and the reason in `error`.
QString mount(const QString &object, QString *error = nullptr);

// Unmounts a volume (Filesystem.Unmount). false and the reason in `error` if it fails, e.g. the target is busy.
bool unmount(const QString &object, QString *error = nullptr);
// Safely removes the drive: it is switched off (Drive.PowerOff), so it can be pulled out.
bool powerOff(const QString &drive, QString *error = nullptr);

// Calls `onChange` (in the thread of `parent`) a moment after a drive appears, goes away, is mounted or unmounted.
// The watcher lives as long as `parent`.
void watch(QObject *parent, std::function<void()> onChange);
} // namespace mango::udisks
