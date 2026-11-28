#include "ArchiveView.hpp"
#include "Icons.hpp"
#include "Theme.hpp"
#include <QCollator>
#include <QContextMenuEvent>
#include <QFileInfo>
#include <QHeaderView>
#include <QItemSelectionModel>
#include <QKeyEvent>
#include <QPainter>
#include <QStandardItemModel>
#include <QStyle>
#include <QStyledItemDelegate>
#include <QTreeView>
#include <QVBoxLayout>
#include <algorithm>

namespace {
enum Role { InnerRole = Qt::UserRole + 1, DirRole, SizeRole, MessageRole };

QString sizeText(qint64 b) { // decimal units, like the file list
  if (b < 0) {
    return QStringLiteral("—");
  }
  static const char *units[] = {"B", "KB", "MB", "GB", "TB"};
  double v = static_cast<double>(b);
  int u = 0;
  while (v >= 1000.0 && u < 4) {
    v /= 1000.0;
    ++u;
  }
  if (u == 0) {
    return QString::number(b) + QStringLiteral(" B");
  }
  return QString::number(v, 'f', v < 10.0 ? 1 : 0) + QLatin1Char(' ') + QLatin1String(units[u]);
}

QString nameOf(const mango::archive::Entry &e) { return e.path.section(QLatin1Char('/'), -1); }

// The same look as the rows of the file list.
class ArchiveDelegate : public QStyledItemDelegate {
public:
  using QStyledItemDelegate::QStyledItemDelegate;

  QSize sizeHint(const QStyleOptionViewItem &o, const QModelIndex &) const override {
    return {o.rect.width(), mango::theme::metrics::rowHeight};
  }

  void paint(QPainter *p, const QStyleOptionViewItem &o, const QModelIndex &idx) const override {
    using namespace mango::theme;
    const QModelIndex nameIdx = idx.siblingAtColumn(0);
    const bool msg = nameIdx.data(MessageRole).toBool();
    p->save();
    p->setRenderHint(QPainter::Antialiasing);
    const QRect r = o.rect.adjusted(2, 1, -2, -1);
    const bool sel = (o.state & QStyle::State_Selected) != 0;
    const bool hov = (o.state & QStyle::State_MouseOver) != 0;
    if (!msg && (sel || hov)) {
      p->setPen(Qt::NoPen);
      p->setBrush(elevated);
      p->drawRoundedRect(r, metrics::radiusSmall, metrics::radiusSmall);
    }
    if (!msg && sel && idx.column() == 0) {
      p->setBrush(accent);
      p->drawRoundedRect(QRect(r.left(), r.top() + 4, 2, r.height() - 8), 1, 1);
    }
    if (idx.column() == 0) {
      const QString name = idx.data().toString();
      if (msg) {
        p->setPen(textDim);
        p->drawText(r.adjusted(10, 0, -8, 0), Qt::AlignVCenter, name);
      } else {
        const bool isDir = nameIdx.data(DirRole).toBool();
        const QRect icr(r.left() + 8, r.top() + (r.height() - 16) / 2, 16, 16);
        const auto kind =
            isDir ? mango::icons::Kind::Folder : mango::icons::kindForSuffix(QFileInfo(name).suffix().toLower());
        mango::icons::paint(p, kind, icr);
        p->setPen(isDir ? accent : text);
        const QRect tr(icr.right() + 8, r.top(), r.right() - icr.right() - 14, r.height());
        p->drawText(tr, Qt::AlignVCenter, p->fontMetrics().elidedText(name, Qt::ElideMiddle, tr.width()));
      }
    } else if (idx.column() == 1) {
      p->setPen(textDim);
      p->drawText(r.adjusted(4, 0, -8, 0), Qt::AlignVCenter | Qt::AlignRight, idx.data().toString());
    } else {
      p->setPen(textDim);
      p->drawText(r.adjusted(10, 0, -4, 0), Qt::AlignVCenter | Qt::AlignLeft, idx.data().toString());
    }
    p->restore();
  }
};
} // namespace

ArchiveView::ArchiveView(QWidget *parent) : QWidget(parent) {
  model_ = new QStandardItemModel(this);
  model_->setHorizontalHeaderLabels({tr("Name"), tr("Size"), tr("Date Modified")});
  view_ = new QTreeView;
  view_->setModel(model_);
  view_->setItemDelegate(new ArchiveDelegate(view_));
  view_->setFrameShape(QFrame::NoFrame);
  view_->setRootIsDecorated(false);
  view_->setUniformRowHeights(true);
  view_->setItemsExpandable(false);
  view_->setMouseTracking(true);
  view_->setSelectionMode(QAbstractItemView::ExtendedSelection);
  view_->setSelectionBehavior(QAbstractItemView::SelectRows);
  view_->setEditTriggers(QAbstractItemView::NoEditTriggers);
  view_->setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
  view_->header()->setStretchLastSection(false);
  view_->header()->setSectionResizeMode(0, QHeaderView::Stretch);
  view_->header()->setSectionResizeMode(1, QHeaderView::Fixed);
  view_->header()->setSectionResizeMode(2, QHeaderView::Fixed);
  view_->header()->resizeSection(1, 100);
  view_->header()->resizeSection(2, 168);
  view_->installEventFilter(this);
  view_->viewport()->installEventFilter(this); // the context menu event arrives at the viewport
  connect(view_, &QAbstractItemView::activated, this, &ArchiveView::activateRow);
  connect(view_->selectionModel(), &QItemSelectionModel::selectionChanged, this, [this] { emitSummary(); });
  auto *l = new QVBoxLayout(this);
  l->setContentsMargins(0, 0, 0, 0);
  l->addWidget(view_);
}

QString ArchiveView::virtualPath() const {
  if (inner_.isEmpty()) {
    return archive_;
  }
  return archive_ + QLatin1Char('/') + inner_;
}

void ArchiveView::open(const QString &archive, const QString &inner) {
  archive_ = archive;
  inner_ = inner;
  message_.clear();
  pendingSelect_.clear();
  ready_ = false;
  children_.clear();
  dirs_.clear();
  rebuild();
}

void ArchiveView::clear() {
  archive_.clear();
  inner_.clear();
  message_.clear();
  ready_ = false;
  children_.clear();
  dirs_.clear();
  model_->removeRows(0, model_->rowCount());
}

void ArchiveView::setEntries(const QList<mango::archive::Entry> &entries, const QString &error) {
  children_.clear();
  dirs_.clear();
  dirs_.insert(QString());
  // The archive may omit the entries of folders: they are made up from the paths of the items.
  QHash<QString, mango::archive::Entry> all;
  for (mango::archive::Entry e : entries) {
    if (e.path.isEmpty()) {
      continue;
    }
    qsizetype slash = -1;
    while ((slash = e.path.indexOf(QLatin1Char('/'), slash + 1)) > 0) {
      const QString anc = e.path.left(slash);
      if (!all.contains(anc)) {
        mango::archive::Entry d;
        d.path = anc;
        d.dir = true;
        all.insert(anc, d);
      }
    }
    all.insert(e.path, e);
  }
  for (auto it = all.cbegin(); it != all.cend(); ++it) {
    const qsizetype cut = it.key().lastIndexOf(QLatin1Char('/'));
    children_[cut > 0 ? it.key().left(cut) : QString()].append(it.value());
    if (it.value().dir) {
      dirs_.insert(it.key());
    }
  }
  ready_ = true;
  message_ = error;
  if (message_.isEmpty() && all.isEmpty()) {
    message_ = tr("The archive is empty");
  }
  if (message_.isEmpty() && !inner_.isEmpty() && !dirs_.contains(inner_)) {
    inner_.clear(); // a path that is not in the archive: show the root
    emit navigated(virtualPath());
  }
  rebuild();
}

void ArchiveView::enter(const QString &inner) {
  inner_ = inner;
  rebuild();
  emit navigated(virtualPath());
}

bool ArchiveView::goUp() {
  if (inner_.isEmpty()) {
    return false;
  }
  const QString from = inner_;
  const qsizetype cut = inner_.lastIndexOf(QLatin1Char('/'));
  enter(cut > 0 ? inner_.left(cut) : QString());
  // enter() has built the list already: select the folder we came out of
  for (int r = 0; r < model_->rowCount(); ++r) {
    if (model_->index(r, 0).data(InnerRole).toString() == from) {
      view_->selectionModel()->setCurrentIndex(model_->index(r, 0), QItemSelectionModel::ClearAndSelect |
                                                                         QItemSelectionModel::Rows);
      view_->scrollTo(model_->index(r, 0), QAbstractItemView::PositionAtCenter);
      break;
    }
  }
  return true;
}

void ArchiveView::rebuild() {
  model_->removeRows(0, model_->rowCount());
  const auto addMessage = [this](const QString &text) {
    QList<QStandardItem *> row{new QStandardItem(text), new QStandardItem, new QStandardItem};
    for (QStandardItem *it : row) {
      it->setFlags(Qt::NoItemFlags);
    }
    row[0]->setData(true, MessageRole);
    model_->appendRow(row);
  };
  if (!ready_) {
    addMessage(tr("Reading the archive…"));
    emitSummary();
    return;
  }
  if (!message_.isEmpty()) {
    addMessage(message_);
    emitSummary();
    return;
  }
  QList<mango::archive::Entry> items = children_.value(inner_);
  QCollator coll;
  coll.setNumericMode(true);
  coll.setCaseSensitivity(Qt::CaseInsensitive);
  std::sort(items.begin(), items.end(), [&coll](const mango::archive::Entry &a, const mango::archive::Entry &b) {
    if (a.dir != b.dir) {
      return a.dir; // folders first
    }
    return coll.compare(nameOf(a), nameOf(b)) < 0;
  });
  for (const mango::archive::Entry &e : items) {
    auto *name = new QStandardItem(nameOf(e));
    name->setData(e.path, InnerRole);
    name->setData(e.dir, DirRole);
    name->setData(e.size, SizeRole);
    auto *size = new QStandardItem(e.dir ? QString() : sizeText(e.size));
    auto *time = new QStandardItem(e.time.isValid() ? e.time.toString(QStringLiteral("dd.MM.yyyy HH:mm")) : QString());
    model_->appendRow(QList<QStandardItem *>{name, size, time});
  }
  if (model_->rowCount() > 0) {
    view_->selectionModel()->setCurrentIndex(model_->index(0, 0), QItemSelectionModel::NoUpdate);
  }
  emitSummary();
}

void ArchiveView::activateRow(const QModelIndex &idx) {
  const QModelIndex n = idx.siblingAtColumn(0);
  if (!n.isValid() || n.data(MessageRole).toBool()) {
    return;
  }
  const QString inner = n.data(InnerRole).toString();
  if (n.data(DirRole).toBool()) {
    enter(inner);
  } else {
    emit openFile(inner);
  }
}

QStringList ArchiveView::selectedInner() const {
  QStringList out;
  const QModelIndexList rows = view_->selectionModel()->selectedRows(0);
  for (const QModelIndex &i : rows) {
    if (!i.data(MessageRole).toBool()) {
      out << i.data(InnerRole).toString();
    }
  }
  return out;
}

bool ArchiveView::selectedIsDir() const {
  const QModelIndexList rows = view_->selectionModel()->selectedRows(0);
  return !rows.isEmpty() && rows.first().data(DirRole).toBool();
}

void ArchiveView::moveCurrent(int delta) {
  const int rows = model_->rowCount();
  if (rows == 0) {
    return;
  }
  const int r = std::clamp(view_->currentIndex().row() + delta, 0, rows - 1);
  const QModelIndex idx = model_->index(r, 0);
  view_->selectionModel()->setCurrentIndex(idx, QItemSelectionModel::ClearAndSelect | QItemSelectionModel::Rows);
  view_->scrollTo(idx);
}

void ArchiveView::emitSummary() {
  if (!ready_ || !message_.isEmpty()) {
    emit summary(ready_ ? message_ : tr("Reading the archive…"));
    return;
  }
  QString s = tr("Items: %1").arg(children_.value(inner_).size());
  const QStringList sel = selectedInner();
  if (!sel.isEmpty()) {
    qint64 bytes = 0;
    const QModelIndexList rows = view_->selectionModel()->selectedRows(0);
    for (const QModelIndex &i : rows) {
      if (!i.data(DirRole).toBool()) {
        bytes += std::max<qint64>(0, i.data(SizeRole).toLongLong());
      }
    }
    s += QStringLiteral("  ·  ") + tr("Selected: %1 (%2)").arg(sel.size()).arg(sizeText(bytes));
  }
  emit summary(s);
}

bool ArchiveView::eventFilter(QObject *o, QEvent *e) {
  if (o == view_ && e->type() == QEvent::FocusIn) {
    emit focused();
  } else if (o == view_->viewport() && e->type() == QEvent::ContextMenu) {
    auto *ce = static_cast<QContextMenuEvent *>(e);
    const QModelIndex hit = view_->indexAt(ce->pos());
    if (hit.isValid() && !hit.data(MessageRole).toBool() && !view_->selectionModel()->isSelected(hit)) {
      view_->selectionModel()->setCurrentIndex(hit, QItemSelectionModel::ClearAndSelect | QItemSelectionModel::Rows);
    }
    emit contextMenu(ce->globalPos());
    return true;
  } else if (o == view_ && e->type() == QEvent::KeyPress) {
    auto *ke = static_cast<QKeyEvent *>(e);
    if (ke->modifiers() == Qt::NoModifier) {
      switch (ke->key()) {
      case Qt::Key_Backspace:
      case Qt::Key_H:
        emit upRequested();
        return true;
      case Qt::Key_J: moveCurrent(1); return true;
      case Qt::Key_K: moveCurrent(-1); return true;
      case Qt::Key_L: {
        const QModelIndex c = view_->currentIndex();
        if (c.isValid()) {
          activateRow(c);
        }
        return true;
      }
      default: break;
      }
    }
  }
  return QWidget::eventFilter(o, e);
}