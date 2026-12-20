// src/OpenWith.hpp
#pragma once
#include <QList>
#include <QString>
#include <QStringList>

namespace mango::apps {
    struct App {
        QString id;   // "firefox.desktop"
        QString name; // localized
        QString exec; // Exec= line with field codes
        QString icon;
        bool archiver = false; // the desktop file says "Archiving" or "Compression"
    };

    // Applications that can open this MIME type (and its parent types), the default one first.
    QList<App> appsForMime(const QString &mime);

    // Starts the application with the files (one process for %F/%U, one per file for %f/%u).
    bool launch(const App &app, const QStringList &paths);

    // The application chosen for this type in mimeapps.list (empty id = none is chosen).
    App defaultFor(const QString &mime);

    // Makes the application the default for the type (xdg-mime), so it opens such files from now on.
    bool setDefault(const QString &mime, const QString &appId);
} // namespace mango::apps