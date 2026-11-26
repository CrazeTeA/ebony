// src/FsUtil.hpp
#pragma once
#include <QSet>
#include <QString>
#include <functional>

namespace mango::fsutil {
    struct Totals {
        qint64 bytes = 0;
        qint64 files = 0;
        qint64 dirs = 0;
        bool cancelled = false;
    };

    // Mount points of remote, virtual and FUSE-based file systems (slow or unsafe to crawl).
    QSet<QString> remoteMounts();

    // Recursive totals of a folder. Symlinks are not followed; remote mounts below the folder are skipped.
    // `cancelled` is polled every few hundred entries. `mounts` may be null (then it is read here).
    Totals folderTotals(const QString &path, const std::function<bool()> &cancelled, const QSet<QString> *mounts = nullptr);
} // namespace mango::fsutil