#include "FileManagerService.hpp"
#include "MainWindow.hpp"
#include <QDBusConnection>
#include <QFileInfo>
#include <QSet>
#include <QUrl>
#include <QDebug>

FileManagerService::FileManagerService(MainWindow *w) : QObject(w), w_(w) {}

bool FileManagerService::start() {
    QDBusConnection bus = QDBusConnection::sessionBus();
    if (!bus.isConnected()) {
        return false;
    }
    if (!bus.registerObject(QStringLiteral("/org/freedesktop/FileManager1"), this, QDBusConnection::ExportAllSlots)) {
        return false;
    }
    if (!bus.registerService(QStringLiteral("org.freedesktop.FileManager1"))) {
        qWarning() << "ebony: org.freedesktop.FileManager1 is owned by another file manager";
        return false;
    }
    return true;
}

// The same handling for all three calls: a folder is opened, a file is shown in its folder, selected.
void FileManagerService::open(const QStringList &uris) {
    QStringList paths;
    QSet<QString> seenFolders; // several files of one folder: one tab
    for (const QString &uri : uris) {
        const QUrl url(uri);
        const QString p = url.isLocalFile() ? url.toLocalFile() : QString();
        if (p.isEmpty() || !QFileInfo::exists(p)) {
            continue;
        }
        const QFileInfo fi(p);
        const QString folder = fi.isDir() ? fi.absoluteFilePath() : fi.absolutePath();
        if (!seenFolders.contains(folder)) {
            seenFolders.insert(folder);
            paths << p;
        }
    }
    w_->openPaths(paths, false);
}

void FileManagerService::ShowFolders(const QStringList &uriList, const QString &) { open(uriList); }
void FileManagerService::ShowItems(const QStringList &uriList, const QString &) { open(uriList); }
void FileManagerService::ShowItemProperties(const QStringList &uriList, const QString &) { open(uriList); }