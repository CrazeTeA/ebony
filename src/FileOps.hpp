#pragma once
#include <QString>
#include <QStringList>

namespace mango::fileops {
  struct OpResult {
    int ok = 0;
    int failed = 0;
    QString firstError;
  };

  // Свободное имя в каталоге: "a.txt" -> "a_copy.txt" -> "a_copy2.txt"; "x.tar.gz" -> "x_copy.tar.gz".
  QString uniqueName(const QString &dir, const QString &name);

  // Копирование/перенос. Существующие файлы не перезаписываются (берётся свободное имя).
  // Блокирующая функция: вызывать только из рабочего потока.
  OpResult copyOrMove(const QStringList &sources, const QString &dstDir, bool move);

  OpResult moveToTrash(const QStringList &paths);
  OpResult removePermanently(const QStringList &paths);

  // The trash (freedesktop.org Trash specification): $XDG_DATA_HOME/Trash/{files,info}
  QString trashDir();
  bool isTrashRoot(const QString &path); // the "files" folder of the trash itself
  OpResult restoreFromTrash(const QStringList &paths);
  OpResult deleteFromTrash(const QStringList &paths);
  OpResult emptyTrash();
} // namespace mango::fileops