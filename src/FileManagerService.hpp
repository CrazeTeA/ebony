#pragma once
#include <QObject>
#include <QStringList>

class MainWindow;

// org.freedesktop.FileManager1: lets other programs ("Show in folder" in browsers, messengers, ...)
// open Ebony with a folder or a file shown.
class FileManagerService : public QObject {
    Q_OBJECT
    Q_CLASSINFO("D-Bus Interface", "org.freedesktop.FileManager1")
  public:
    explicit FileManagerService(MainWindow *w);
    bool start(); // false if there is no session bus or another file manager owns the name

public slots:
  void ShowFolders(const QStringList &uriList, const QString &startupId);
    void ShowItems(const QStringList &uriList, const QString &startupId);
    void ShowItemProperties(const QStringList &uriList, const QString &startupId);

private:
    void open(const QStringList &uris);
    MainWindow *w_;
};