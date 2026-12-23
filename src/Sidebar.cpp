#include "Sidebar.hpp"
#include "Theme.hpp"
#include <QDragEnterEvent>
#include <QDragLeaveEvent>
#include <QDragMoveEvent>
#include <QDropEvent>
#include <QMimeData>
#include <QPainter>
#include <QStyledItemDelegate>
#include <QUrl>
#include <QElapsedTimer>
#include <QFocusEvent>
#include <QKeyEvent>

namespace {
constexpr int kRolePath = Qt::UserRole;
constexpr int kRoleSection = Qt::UserRole + 1;
constexpr int kRoleKind = Qt::UserRole + 2;
constexpr int kExpandedW = 168;
constexpr int kCollapsedW = 52;
  int latinKey(const QKeyEvent *ke) {
    const int k = ke->key();
    if (k >= Qt::Key_A && k <= Qt::Key_Z) {
      return k;
    }
    switch (ke->nativeScanCode()) {
      case 42: return Qt::Key_G;
      case 43: return Qt::Key_H;
      case 44: return Qt::Key_J;
      case 45: return Qt::Key_K;
      case 46: return Qt::Key_L;
      default: return k;
    }
  }
} // namespace

class SidebarDelegate : public QStyledItemDelegate {
public:
  explicit SidebarDelegate(Sidebar *sb) : QStyledItemDelegate(sb), sb_(sb) {}

  QSize sizeHint(const QStyleOptionViewItem &, const QModelIndex &idx) const override {
    const bool section = idx.data(kRoleSection).toBool();
    const int h = section ? (sb_->collapsed() ? 12 : 30) : 32;
    return {sb_->width() - 12, h};
  }

  void paint(QPainter *p, const QStyleOptionViewItem &o, const QModelIndex &idx) const override {
    using namespace mango::theme;
    p->save();
    p->setRenderHint(QPainter::Antialiasing);
    const QRect r = o.rect;
    if (idx.data(kRoleSection).toBool()) {
      if (sb_->collapsed()) {
        p->setPen(border);
        p->drawLine(r.left() + 10, r.center().y(), r.right() - 10, r.center().y());
      } else {
        QFont f = p->font();
        f.setPixelSize(11);
        f.setBold(true);
        f.setLetterSpacing(QFont::AbsoluteSpacing, 0.8);
        p->setFont(f);
        p->setPen(textDim);
        p->drawText(r.adjusted(10, 8, 0, 0), Qt::AlignLeft | Qt::AlignVCenter, idx.data().toString().toUpper());
      }
      p->restore();
      return;
    }
    const bool sel = (o.state & QStyle::State_Selected) != 0;
    const bool hov = (o.state & QStyle::State_MouseOver) != 0;
    const bool drop = idx.row() == sb_->dropRow(); // над этим местом сейчас держат перетаскиваемые файлы
    const QRect row = r.adjusted(2, 1, -2, -1);
    if (sel || hov || drop) {
      p->setPen(Qt::NoPen);
      p->setBrush(elevated);
      p->drawRoundedRect(row, metrics::radiusSmall, metrics::radiusSmall);
    }
    if (drop) {
      p->setPen(QPen(accent, 1.5));
      p->setBrush(Qt::NoBrush);
      p->drawRoundedRect(row.adjusted(1, 1, -1, -1), metrics::radiusSmall, metrics::radiusSmall);
    }
    if (sel) {
      p->setPen(Qt::NoPen);
      p->setBrush(accent);
      p->drawRoundedRect(QRect(row.left(), row.top() + 6, 2, row.height() - 12), 1, 1);
    }
    if (sel && sb_->hasFocus()) {
      p->setPen(QPen(accent, 1));
      p->setBrush(Qt::NoBrush);
      p->drawRoundedRect(row.adjusted(0, 0, -1, -1), metrics::radiusSmall, metrics::radiusSmall);
    }
    const int iconX = sb_->collapsed() ? row.center().x() - 8 : row.left() + 10;
    const QRect icr(iconX, row.center().y() - 8, 16, 16);
    const QVariant dot = idx.data(Sidebar::kDotRole);
    if (dot.isValid()) {
      p->save();
      p->setRenderHint(QPainter::Antialiasing);
      p->setPen(Qt::NoPen);
      p->setBrush(dot.value<QColor>());
      p->drawEllipse(icr.center() + QPoint(1, 1), 6, 6);
      p->restore();
    } else {
      mango::icons::paint(p, static_cast<mango::icons::Kind>(idx.data(kRoleKind).toInt()), icr);
    }
    if (!sb_->collapsed()) {
      p->setPen(sel ? accent : text);
      const QRect textRect(icr.right() + 10, row.top(), row.right() - icr.right() - 14, row.height());
      p->drawText(textRect, Qt::AlignVCenter,
                  p->fontMetrics().elidedText(idx.data().toString(), Qt::ElideRight, textRect.width()));
    }
    p->restore();
  }

private:
  const Sidebar *sb_;
};

Sidebar::Sidebar(QWidget *parent) : QListWidget(parent) {
  setObjectName(QStringLiteral("Sidebar"));
  setItemDelegate(new SidebarDelegate(this));
  setMouseTracking(true);
  setFocusPolicy(Qt::StrongFocus); // клавиатура остаётся в файловой панели
  setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
  setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
  setFixedWidth(kExpandedW);
  // Приём файлов. Не вызывать здесь setDragDropMode(): оно заодно выключает acceptDrops.
  // Встроенный drag and drop списка (вставка элементов) по умолчанию и так отключён,
  // а события перетаскивания обрабатываются в переопределениях ниже.
  setAcceptDrops(true);

  // Один клик = переход (itemActivated по умолчанию требует двойной клик).
  const auto emitPath = [this](QListWidgetItem *it) {
    const QString p = it->data(kRolePath).toString();
    if (!p.isEmpty()) {
      emit pathRequested(p);
    }
  };
  connect(this, &QListWidget::itemClicked, this, emitPath);
  connect(this, &QListWidget::itemActivated, this, emitPath); // Enter
}

void Sidebar::addSection(const QString &title) {
  auto *it = new QListWidgetItem(title);
  it->setData(kRoleSection, true);
  it->setFlags(Qt::NoItemFlags); // не выбирается и не кликается
  addItem(it);
}

void Sidebar::addPlace(const QString &label, const QString &path, mango::icons::Kind kind) {
  auto *it = new QListWidgetItem(label);
  it->setData(kRolePath, path);
  it->setData(kRoleKind, static_cast<int>(kind));
  it->setToolTip(label + QLatin1Char('\n') + path);
  addItem(it);
}

void Sidebar::addTag(const QString &name, const QColor &color) {
  auto *it = new QListWidgetItem(name);
  it->setData(kRolePath, QString(QStringLiteral("tag:") + name));
  it->setData(kRoleKind, static_cast<int>(mango::icons::Kind::Folder));
  it->setData(kDotRole, color);
  it->setToolTip(name);
  addItem(it);
}

void Sidebar::setCollapsed(bool on) {
  if (collapsed_ == on) {
    return;
  }
  collapsed_ = on;
  setFixedWidth(on ? kCollapsedW : kExpandedW);
  scheduleDelayedItemsLayout();
  viewport()->update();
}

void Sidebar::setCurrentPath(const QString &path) {
  for (int i = 0; i < count(); ++i) {
    if (item(i)->data(kRolePath).toString() == path) {
      setCurrentRow(i);
      return;
    }
  }
  clearSelection();
  setCurrentItem(nullptr);
}

// ---------- Drag and Drop: файлы можно бросать на места, закладки и диски ----------

int Sidebar::placeRowAt(const QPoint &viewportPos) const {
  const QListWidgetItem *it = itemAt(viewportPos);
  if (it == nullptr || it->data(kRolePath).toString().isEmpty()) {
    return -1; // пустое место или заголовок секции
  }
  return row(it);
}

void Sidebar::setDropRow(int row) {
  if (dropRow_ != row) {
    dropRow_ = row;
    viewport()->update();
  }
}

void Sidebar::dragEnterEvent(QDragEnterEvent *e) {
  if (e->mimeData()->hasUrls()) {
    e->acceptProposedAction();
  } else {
    e->ignore();
  }
}

void Sidebar::dragMoveEvent(QDragMoveEvent *e) {
  const int r = placeRowAt(e->position().toPoint());
  setDropRow(r);
  if (r >= 0 && e->mimeData()->hasUrls()) {
    e->acceptProposedAction();
  } else {
    e->ignore();
  }
}

void Sidebar::dragLeaveEvent(QDragLeaveEvent *e) {
  setDropRow(-1);
  e->accept();
}

void Sidebar::dropEvent(QDropEvent *e) {
  const int r = placeRowAt(e->position().toPoint());
  setDropRow(-1);
  if (r < 0 || !e->mimeData()->hasUrls()) {
    e->ignore();
    return;
  }
  QStringList paths;
  for (const QUrl &u : e->mimeData()->urls()) {
    if (u.isLocalFile()) {
      paths << u.toLocalFile();
    }
  }
  if (paths.isEmpty()) {
    e->ignore();
    return;
  }
  e->acceptProposedAction(); // Copy / Move / Link выбираются модификаторами клавиатуры
  emit filesDropped(paths, item(r)->data(kRolePath).toString(), static_cast<int>(e->dropAction()));
}

int Sidebar::nextPlaceRow(int from, int step) const {
  for (int r = from + step; r >= 0 && r < count(); r += step) {
    if (!item(r)->data(kRolePath).toString().isEmpty()) {
      return r;
    }
  }
  return -1;
}

void Sidebar::focusSidebar() {
  if (currentRow() < 0 || item(currentRow())->data(kRolePath).toString().isEmpty()) {
    const int first = nextPlaceRow(-1, 1);
    if (first >= 0) {
      setCurrentRow(first);
    }
  }
  setFocus();
}

void Sidebar::focusInEvent(QFocusEvent *e) {
  QListWidget::focusInEvent(e);
  viewport()->update();
}

void Sidebar::focusOutEvent(QFocusEvent *e) {
  QListWidget::focusOutEvent(e);
  viewport()->update();
}

void Sidebar::keyPressEvent(QKeyEvent *e) {
  const Qt::KeyboardModifiers mods = e->modifiers();
  const int key = latinKey(e);

  if (vimMode_ && mods == Qt::ShiftModifier && key == Qt::Key_G) {
    const int last = nextPlaceRow(count(), -1);
    if (last >= 0) {
      setCurrentRow(last);
    }
    return;
  }

  if (mods == Qt::NoModifier) {
    const bool vimKey = key == Qt::Key_J || key == Qt::Key_K || key == Qt::Key_H ||
                    key == Qt::Key_L || key == Qt::Key_G;
    if (vimKey && !vimMode_) {
      QListWidget::keyPressEvent(e); // type-ahead: jump to the place that starts with the typed letter
      return;
    }
    switch (key) {
    case Qt::Key_J:
    case Qt::Key_Down: {
      const int next = nextPlaceRow(currentRow(), 1);
      if (next >= 0) {
        setCurrentRow(next);
      }
      return;
    }
    case Qt::Key_K:
    case Qt::Key_Up: {
      const int prev = nextPlaceRow(currentRow() < 0 ? count() : currentRow(), -1);
      if (prev >= 0) {
        setCurrentRow(prev);
      }
      return;
    }
    case Qt::Key_Home: {
      const int first = nextPlaceRow(-1, 1);
      if (first >= 0) {
        setCurrentRow(first);
      }
      return;
    }
    case Qt::Key_End: {
      const int last = nextPlaceRow(count(), -1);
      if (last >= 0) {
        setCurrentRow(last);
      }
      return;
    }
    case Qt::Key_G: {
      static QElapsedTimer lastG;
      if (lastG.isValid() && lastG.elapsed() < 600) {
        lastG.invalidate();
        const int first = nextPlaceRow(-1, 1);
        if (first >= 0) {
          setCurrentRow(first);
        }
      } else {
        lastG.start();
      }
      return;
    }
    case Qt::Key_L:
    case Qt::Key_Right:
    case Qt::Key_Return:
    case Qt::Key_Enter:
      if (QListWidgetItem *it = currentItem()) {
        const QString p = it->data(kRolePath).toString();
        if (!p.isEmpty()) {
          emit pathRequested(p);
        }
      }
      return;
    case Qt::Key_H:
    case Qt::Key_Left:
    case Qt::Key_Escape:
      emit escapeRequested();
      return;
    default:
      break;
    }
  }
  QListWidget::keyPressEvent(e);
}