#pragma once
#include "PickerDialog.hpp"
#include <QDBusContext>
#include <QDBusObjectPath>
#include <QObject>
#include <QPointer>
#include <QVariantMap>

class QDialog;

// org.freedesktop.impl.portal.Request: the portal calls Close() when the application cancels the request.
class PortalRequest : public QObject {
    Q_OBJECT
    Q_CLASSINFO("D-Bus Interface", "org.freedesktop.impl.portal.Request")
  public:
    explicit PortalRequest(QDialog *dlg);
    bool closed() const { return closed_; }

public slots:
  void Close();

private:
    QPointer<QDialog> dlg_;
    bool closed_ = false;
};

// org.freedesktop.impl.portal.FileChooser: the file chooser of the desktop portal, made by Ebony.
// Every call opens a PickerDialog; the reply is sent when it is closed (a delayed reply).
class FileChooserBackend : public QObject, protected QDBusContext {
    Q_OBJECT
    Q_CLASSINFO("D-Bus Interface", "org.freedesktop.impl.portal.FileChooser")
  public:
    explicit FileChooserBackend(QObject *parent);
    bool start();
    bool busy() const { return open_ > 0; } // a chooser is on the screen

public slots:
  void OpenFile(const QDBusObjectPath &handle, const QString &app_id, const QString &parent_window,
                const QString &title, const QVariantMap &options);
    void SaveFile(const QDBusObjectPath &handle, const QString &app_id, const QString &parent_window,
                  const QString &title, const QVariantMap &options);
    void SaveFiles(const QDBusObjectPath &handle, const QString &app_id, const QString &parent_window,
                   const QString &title, const QVariantMap &options);

private:
    void run(PickerOptions::Kind kind, const QDBusObjectPath &handle, const QString &title, const QVariantMap &options);

    int open_ = 0;
};