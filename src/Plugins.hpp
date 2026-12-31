#pragma once
#include <QHash>
#include <QJsonObject>
#include <QList>
#include <QObject>
#include <QPixmap>
#include <QSize>
#include <QString>
#include <QStringList>
#include <QWidget>
#include <functional>

class CommandPalette;
class PluginService;
class QMenu;
class QShortcut;
class QTimer;

namespace mango::plugins {
enum class Corner { TopLeft, TopRight, BottomLeft, BottomRight };

// What a command works on: the selected paths of the active pane and its current folder.
struct Context {
  QStringList selection;
  QString folder;
};

// One command of an action plugin: [command.<id>] in plugin.ini.
struct Command {
  QString id, title;
  QStringList argv;    // "run" split into words; argv[0] is the program
  QString programPath; // absolute path of "./script" inside the plugin folder, or ""
  QString menu = QStringLiteral("none"); // none | selection | background | both
  QString key;                           // shortcut (portable text) or ""
  QString when;                          // "" | file | dir | ext:a,b
  bool palette = true;
  bool showOutput = false; // the last lines the command printed go to a banner
  bool usesSelection = false;
  int timeout = 300; // seconds
};

  // [service] of an action plugin: a background program that gets events and may ask Ebony for a few things.
  struct Service {
    bool present = false;
    QStringList argv;
    QString programPath;
    QStringList events; // folder.changed, selection.changed, operation.finished, theme.changed
    QStringList api;    // notify, navigate, context
  };

  // plugin.ini of one plugin, already checked. error is empty if the plugin can be used.
  struct Manifest {
  QString id, name, version, author, description, type;
  QString dir; // canonical path of the plugin folder
  QString error;
  // type = decoration
  QString image; // canonical path, inside dir
  int frames = 1;
  int columns = 0; // 0 = all frames in one row
  int fps = 8;
  int size = 96; // height on the screen, px
  int margin = 12;
  double opacity = 1.0;
  Corner corner = Corner::BottomRight;
  QString play = QStringLiteral("always"); // always | operation (only while the operation queue works)
  // type = action
  QList<Command> commands;
  QString fsRead = QStringLiteral("none");   // none | selection | folder
  QString fsWrite = QStringLiteral("none");  // none | selection-folder | folder
    bool network = false;
    Service service;
    // type = script
    QString scriptMain; // canonical path of the .luau file, inside dir

  bool ok() const { return error.isEmpty(); }
  // What was approved by the user: a plugin that asks for something else must be approved again.
  QString signature() const {
    QString s = fsRead + QLatin1Char('|') + fsWrite + QLatin1Char('|') +
                (network ? QStringLiteral("net") : QStringLiteral("nonet"));
    if (service.present) { // the events and methods the user approved
      s += QStringLiteral("|svc:") + service.api.join(QLatin1Char(',')) + QLatin1Char(':') +
           service.events.join(QLatin1Char(','));
    }
    return s;
  }
};

  Manifest loadManifest(const QString &dir);
  // bubblewrap arguments for the access the plugin declared (without the program to run)
  QStringList sandboxArgs(const Manifest &m, const Context &ctx);
// "when" of a command against the selected paths: "" / file / dir / ext:png,jpg
bool matchesWhen(const QString &when, const QStringList &selection);
} // namespace mango::plugins

// A picture or an animation in a corner of the window. It takes no input and runs no code of the plugin.
class DecorationOverlay : public QWidget {
  Q_OBJECT
public:
  DecorationOverlay(const mango::plugins::Manifest &m, QWidget *host, QWidget *anchor);
  bool valid() const { return valid_; }
  void setActive(bool on); // play = operation: bounce while the queue works, rest on the first frame otherwise

protected:
  bool eventFilter(QObject *o, QEvent *e) override;
  void paintEvent(QPaintEvent *) override;

private:
  void reposition();
  void tick();

  mango::plugins::Manifest m_;
  QWidget *anchor_;
  QPixmap sheet_; // the sprite sheet, already scaled to the size on the screen
  QSize frame_;   // one frame on the screen
  int columns_ = 1;
  int index_ = 0;
  bool valid_ = false;
  QTimer *timer_ = nullptr;
};

// Finds the plugins, keeps the list of the enabled ones, shows decorations, adds menu items, palette
// commands and shortcuts of action plugins and runs their commands in a sandbox.
class PluginManager : public QObject {
  Q_OBJECT
public:
  PluginManager(QWidget *host, QWidget *anchor, CommandPalette *palette);
  ~PluginManager() override;
  QString dir() const; // ~/.config/ebony/plugins
  const QList<mango::plugins::Manifest> &plugins() const { return list_; }
  bool isEnabled(const QString &id) const;
  void requestToggle(const QString &id); // an action plugin shows its permissions first
  void reload();                          // rescan the folder
  void setContextProvider(std::function<mango::plugins::Context()> f) { context_ = std::move(f); }
  void setNavigator(std::function<void(const QString &)> f) { navigate_ = std::move(f); }
  // Events for plugins with a service; the window calls these.
  void folderChanged(const QString &folder);
  void selectionMayHaveChanged();
  void operationFinished(bool ok, const QString &summary);
  void setBusy(bool busy); // the operation queue works: decorations with play = operation move

signals:
  void message(const QString &text, int ms = 3500);

private:
  bool isActive(const mango::plugins::Manifest &m) const;
  void setEnabled(const QString &id, bool on);
  void confirmPermissions(const mango::plugins::Manifest &m);
  void ensureExample() const;
  void rebuildOverlays();
  void rebuildShortcuts();
  void rebuildServices(bool restart);
  void dispatch(const QString &event, const QJsonObject &data);
  void onServiceRequest(const QString &pluginId, qint64 id, const QString &method, const QJsonObject &params);
  void rebuildCommands();
  void extendMenu(QMenu &menu, const QStringList &selection, const QString &folder);
  void runById(const QString &pluginId, const QString &commandId, const mango::plugins::Context &ctx);
  void runCommand(const mango::plugins::Manifest &m, const mango::plugins::Command &c,
                  const mango::plugins::Context &ctx);

  QWidget *host_;
  QWidget *anchor_;
  CommandPalette *palette_;
  QList<mango::plugins::Manifest> list_;
  QHash<QString, DecorationOverlay *> overlays_;
  QHash<QString, PluginService *> services_;
  QTimer *selectionTimer_ = nullptr;
  bool busy_ = false; // the operation queue works
  QStringList lastSelection_;
  std::function<void(const QString &)> navigate_;
  QList<QShortcut *> shortcuts_;
  std::function<mango::plugins::Context()> context_;
};