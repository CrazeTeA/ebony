// src/FsUtil.cpp
#include "FsUtil.hpp"
#include <QByteArray>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QList>

namespace mango::fsutil {
namespace {
bool skipFsType(const QByteArray &t) {
  static const QList<QByteArray> kExact = {"nfs",   "nfs4",    "cifs",    "smb3",     "smbfs",      "9p",
                                           "afs",   "ceph",    "glusterfs", "davfs",   "sshfs",      "fusectl",
                                           "proc",  "sysfs",   "devtmpfs", "devpts",   "cgroup",     "cgroup2",
                                           "pstore", "bpf",    "tracefs", "debugfs",   "securityfs", "configfs",
                                           "autofs"};
  return t.startsWith("fuse.") || kExact.contains(t); // "fuseblk" (local NTFS/exFAT) is not skipped
}

// /proc/self/mountinfo escapes special characters as octal (\040 = space).
QString unescapeMount(const QByteArray &s) {
  QByteArray out;
  for (qsizetype i = 0; i < s.size(); ++i) {
    if (s[i] == '\\' && i + 3 < s.size() && s[i + 1] >= '0' && s[i + 1] <= '7' && s[i + 2] >= '0' &&
        s[i + 2] <= '7' && s[i + 3] >= '0' && s[i + 3] <= '7') {
      out += static_cast<char>(((s[i + 1] - '0') << 6) | ((s[i + 2] - '0') << 3) | (s[i + 3] - '0'));
      i += 3;
    } else {
      out += s[i];
    }
  }
  return QString::fromUtf8(out);
}
} // namespace

QSet<QString> remoteMounts() {
  QSet<QString> out;
  QFile f(QStringLiteral("/proc/self/mountinfo"));
  if (!f.open(QIODevice::ReadOnly)) {
    return out;
  }
  const QList<QByteArray> lines = f.readAll().split('\n');
  for (const QByteArray &l : lines) {
    // id parent maj:min root MOUNTPOINT options [optional...] - FSTYPE source superopts
    const qsizetype dash = l.indexOf(" - ");
    if (dash < 0) {
      continue;
    }
    const QList<QByteArray> head = l.left(dash).split(' ');
    if (head.size() < 5) {
      continue;
    }
    if (skipFsType(l.mid(dash + 3).split(' ').value(0))) {
      out.insert(unescapeMount(head[4]));
    }
  }
  return out;
}

Totals folderTotals(const QString &path, const std::function<bool()> &cancelled, const QSet<QString> *mounts) {
  QSet<QString> own;
  if (mounts == nullptr) {
    own = remoteMounts();
    mounts = &own;
  }
  Totals t;
  QStringList stack{path};
  int n = 0;
  while (!stack.isEmpty()) {
    const QString dir = stack.takeLast();
    QDirIterator it(dir, QDir::Files | QDir::Dirs | QDir::Hidden | QDir::NoDotAndDotDot | QDir::NoSymLinks);
    while (it.hasNext()) {
      it.next();
      if ((++n & 255) == 0 && cancelled && cancelled()) {
        t.cancelled = true;
        return t;
      }
      const QFileInfo fi = it.fileInfo();
      if (fi.isDir()) {
        const QString p = fi.absoluteFilePath();
        if (mounts->contains(p)) {
          continue;
        }
        ++t.dirs;
        stack.push_back(p);
      } else {
        ++t.files;
        t.bytes += fi.size();
      }
    }
  }
  return t;
}
} // namespace mango::fsutil