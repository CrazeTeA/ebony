#pragma once
#include <QFrame>
#include <QHash>
#include <QList>
#include <functional>

namespace settings {
    struct Option;
}
class PluginManager;
class QGridLayout;
class QVBoxLayout;
class QStackedWidget;
class QPushButton;
class QKeyEvent;

// "Settings" card over the window. Pages are built from the table in Settings.cpp, so a change made
// anywhere (also by a shortcut) shows up here, and every change made here is applied and saved at once.
class SettingsPanel : public QFrame {
    Q_OBJECT
  public:
    SettingsPanel(QWidget *host, PluginManager *plugins);
    void dismiss();
    signals:
      void themeRequested(const QString &name);
    void closed();

protected:
    bool eventFilter(QObject *o, QEvent *e) override;
    void keyPressEvent(QKeyEvent *e) override;

private:
    QWidget *buildPage(const QString &id);
    void addOptions(QVBoxLayout *lay, const QString &page);
    void addRow(QVBoxLayout *lay, const settings::Option &o);
    void addThemes(QVBoxLayout *lay);
    void addShortcuts(QVBoxLayout *lay);
    void addPlugins(QVBoxLayout *lay);
    void addAbout(QVBoxLayout *lay);
    void rebuildThemes();
    void syncThemes();
    void rebuildPlugins();
    void reposition();
    // Keyboard: the page list (left) and the controls of the open page (right).
    bool handleKey(QKeyEvent *ke, QWidget *fw);
    QList<QWidget *> controls() const;
    void selectPage(int i);
    void focusNav();
    void focusContent();
    void focusControl(QWidget *w);

    QWidget *host_;
    PluginManager *plugins_;
    QHash<QString, std::function<void()>> sync_; // key -> brings the control in step with the value
    QWidget *themeBox_ = nullptr;
    QWidget *pluginsBox_ = nullptr;
    bool dismissed_ = false;
    QStackedWidget *stack_ = nullptr;
    QList<QPushButton *> navButtons_;
};