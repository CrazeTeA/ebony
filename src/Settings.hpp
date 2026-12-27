#pragma once
#include <QHash>
#include <QList>
#include <QObject>
#include <QString>
#include <QStringList>
#include <QVariant>

class QFileSystemWatcher;
class QTimer;

namespace settings {
    enum class Type { Bool, Choice, Int, Text };

    // One option of the Settings card. The card is built from this table: a new option is a new row
    // in Settings.cpp plus the place of the program that uses it.
    struct Option {
        QString key;     // in ebony.conf: "group/name" or a plain name
        QString page;    // general | appearance | files | keyboard
        QString section; // heading inside the page
        QString title;
        QString hint;
        Type type = Type::Bool;
        QVariant def;
        QStringList values; // Choice: the stored values
        QStringList labels; // Choice: what the user sees
        int min = 0;        // Int
        int max = 100;
        QString suffix;
        QString placeholder; // Text
        QString dependsOn; // Bool key: this row is shown only while that option is on
        bool fontPicker = false; // Text: a list of the installed fonts instead of a field
    };

    const QList<Option> &all();
    const Option *find(const QString &key);
} // namespace settings

class Settings : public QObject {
    Q_OBJECT
  public:
    static Settings &instance();
    QVariant value(const QString &key) const; // saved or default
    bool flag(const QString &key) const { return value(key).toBool(); }
    int number(const QString &key) const { return value(key).toInt(); }
    QString text(const QString &key) const { return value(key).toString(); }
    void set(const QString &key, const QVariant &v); // saved at once, everybody is told
    void reset();                                    // every option of the table back to its default
    void watchFile(); // hot reload: ebony.conf is watched, edits are applied without a restart
    void reload();    // read the values again and tell about those that changed

    signals:
      void changed(const QString &key);
      void reloaded(); // after reload(): the window re-reads what is outside the table

private:
    Settings() = default;
    mutable QHash<QString, QVariant> cache_;
    QFileSystemWatcher *watcher_ = nullptr;
    QTimer *reloadTimer_ = nullptr;
};