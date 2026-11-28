#pragma once
#include "Archive.hpp"
#include <QHash>
#include <QList>
#include <QPoint>
#include <QSet>
#include <QString>
#include <QStringList>
#include <QWidget>

class QModelIndex;
class QStandardItemModel;
class QTreeView;

// An archive shown as a read-only folder: the list of items comes from the archiver, nothing is extracted.
// The pane shows it on its own page and keeps the virtual path "<archive file>/<path inside>".
class ArchiveView : public QWidget {
    Q_OBJECT
  public:
    explicit ArchiveView(QWidget *parent = nullptr);

    bool active() const { return !archive_.isEmpty(); }
    bool ready() const { return ready_; }
    QString archive() const { return archive_; }
    QString virtualPath() const;
    QTreeView *view() const { return view_; }

    void open(const QString &archive, const QString &inner); // the listing is requested by the pane
    void setEntries(const QList<mango::archive::Entry> &entries, const QString &error);
    void enter(const QString &inner);
    bool goUp(); // false at the root of the archive
    void clear();
    QStringList selectedInner() const; // paths inside the archive
    bool selectedIsDir() const;

    signals:
      void navigated(const QString &virtualPath);
    void upRequested();
    void openFile(const QString &inner);
    void contextMenu(const QPoint &global);
    void summary(const QString &text);
    void focused();

protected:
    bool eventFilter(QObject *o, QEvent *e) override;

private:
    void rebuild();
    void activateRow(const QModelIndex &idx);
    void moveCurrent(int delta);
    void emitSummary();

    QTreeView *view_;
    QStandardItemModel *model_;
    QString archive_;
    QString inner_;
    QString message_;       // "File names are encrypted", an error, "empty"
    QString pendingSelect_; // the item to select after going up
    bool ready_ = false;
    QHash<QString, QList<mango::archive::Entry>> children_; // folder inside the archive -> its items
    QSet<QString> dirs_;
};