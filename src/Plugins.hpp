#pragma once
#include <QHash>
#include <QList>
#include <QObject>
#include <QPixmap>
#include <QSize>
#include <QString>
#include <QWidget>

class CommandPalette;
class QTimer;

namespace mango::plugins {
enum class Corner { TopLeft, TopRight, BottomLeft, BottomRight };

// plugin.ini of one plugin, already checked. error is empty if the plugin can be used.
struct Manifest {
  QString id, name, version, author, description, type;
  QString dir;   // canonical path of the plugin folder
  QString error;
  QString image; // canonical path, inside dir
  int frames = 1;
  int columns = 0; // 0 = all frames in one row
  int fps = 8;
  int size = 96; // height on the screen, px
  int margin = 12;
  double opacity = 1.0;
  Corner corner = Corner::BottomRight;
  bool ok() const { return error.isEmpty(); }
};

Manifest loadManifest(const QString &dir);
} // namespace mango::plugins

// A picture or an animation in a corner of the window. It takes no input and runs no code of the plugin.
class DecorationOverlay : public QWidget {
  Q_OBJECT
public:
  DecorationOverlay(const mango::plugins::Manifest &m, QWidget *host, QWidget *anchor);
  bool valid() const { return valid_; }

protected:
  bool eventFilter(QObject *o, QEvent *e) override;
  void paintEvent(QPaintEvent *) override;

private:
  void reposition();
  void tick();

  mango::plugins::Manifest m_;
  QWidget *anchor_;
  QPixmap sheet_;  // the sprite sheet, already scaled to the size on the screen
  QSize frame_;    // one frame on the screen
  int columns_ = 1;
  int index_ = 0;
  bool valid_ = false;
  QTimer *timer_ = nullptr;
};

// Finds the plugins, keeps the list of the enabled ones, shows the decorations and adds the palette commands.
class PluginManager : public QObject {
  Q_OBJECT
public:
  PluginManager(QWidget *host, QWidget *anchor, CommandPalette *palette);
  QString dir() const; // ~/.config/ebony/plugins
  const QList<mango::plugins::Manifest> &plugins() const { return list_; }
  bool isEnabled(const QString &id) const;
  void setEnabled(const QString &id, bool on);
  void reload(); // rescan the folder

signals:
  void message(const QString &text);

private:
  void ensureExample() const;
  void rebuildOverlays();
  void rebuildCommands();

  QWidget *host_;
  QWidget *anchor_;
  CommandPalette *palette_;
  QList<mango::plugins::Manifest> list_;
  QHash<QString, DecorationOverlay *> overlays_;
};