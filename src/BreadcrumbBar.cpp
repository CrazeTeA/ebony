#include "BreadcrumbBar.hpp"
#include "Theme.hpp"
#include <QAbstractItemView>
#include <QAction>
#include <QCoreApplication>
#include <QMenu>
#include <QCompleter>
#include <QDir>
#include <QFileInfo>
#include <QFileSystemModel>
#include <QFocusEvent>
#include <QKeyEvent>
#include <QLineEdit>
#include <QMouseEvent>
#include <QPainter>

namespace {
constexpr int kPadX = 8;
constexpr int kSepW = 14;

// Приводит регистр каждого компонента пути к реальному: "/steam" -> "/Steam".
// Если путь уже существует как есть, возвращается без изменений.
// Сканирование каталога выполняется только при несовпадении регистра.
QString resolveCase(const QString &path) {
  if (QFileInfo::exists(path)) {
    return path;
  }
  QString cur = QStringLiteral("/");
  const QStringList parts = path.split(QLatin1Char('/'), Qt::SkipEmptyParts);
  for (const QString &part : parts) {
    const QDir d(cur);
    QString match;
    if (d.exists(part)) {
      match = part; // точное совпадение важнее
    } else {
      const QStringList names = d.entryList(QDir::AllDirs | QDir::Hidden | QDir::NoDotAndDotDot);
      for (const QString &n : names) {
        if (n.compare(part, Qt::CaseInsensitive) == 0) {
          match = n;
          break;
        }
      }
    }
    if (match.isEmpty()) {
      return path; // компонента нет вообще: оставляем как ввёл пользователь
    }
    cur = d.filePath(match);
  }
  return cur;
}
} // namespace

BreadcrumbBar::BreadcrumbBar(QWidget *p) : QWidget(p) {
  setMouseTracking(true);
  setFixedHeight(mango::theme::metrics::rowHeight + 4);
  fsModel_ = nullptr; // the completer and its model of "/" are created on the first edit: every tab has a bar
  completer_ = nullptr;

  edit_ = new QLineEdit(this);
  edit_->hide();
  edit_->installEventFilter(this);
  connect(edit_, &QLineEdit::returnPressed, this, &BreadcrumbBar::commitEdit);
  connect(edit_, &QLineEdit::textChanged, this, [this] { markInvalid(false); });
}

void BreadcrumbBar::ensureCompleter() {
  if (completer_ != nullptr) {
    return;
  }
  fsModel_ = new QFileSystemModel(this);
  fsModel_->setFilter(QDir::Dirs | QDir::NoDotAndDotDot | QDir::Hidden);
  fsModel_->setRootPath(QStringLiteral("/"));
  completer_ = new QCompleter(fsModel_, this);
  completer_->setCompletionMode(QCompleter::PopupCompletion);
  completer_->setCaseSensitivity(Qt::CaseInsensitive); // "/steam" suggests "/Steam"
  completer_->popup()->setStyleSheet(
      QStringLiteral("QListView{background:%1;color:%2;border:1px solid %3;}"
                     "QListView::item:selected{background:%4;color:%2;}")
          .arg(mango::theme::elevated.name(), mango::theme::text.name(), mango::theme::border.name(),
               mango::theme::surface.name()));
  // The filter is installed AFTER the popup exists: the last installed filter runs first,
  // so Tab/Enter are intercepted before the built-in QCompleter handler.
  completer_->popup()->installEventFilter(this);
  edit_->setCompleter(completer_);
}

QSize BreadcrumbBar::sizeHint() const { return {200, height()}; }

void BreadcrumbBar::setPath(const QString &abs) {
  current_ = QDir::cleanPath(abs);
  labels_.clear();
  paths_.clear();
  labels_ << QStringLiteral("/");
  paths_ << QStringLiteral("/");
  QString acc;
  const QStringList parts = current_.split(QLatin1Char('/'), Qt::SkipEmptyParts);
  for (const QString &part : parts) {
    acc += QLatin1Char('/');
    acc += part;
    labels_ << part;
    paths_ << acc;
  }
  relayout();
  update();
}

void BreadcrumbBar::startEdit() { beginEdit(true); }

void BreadcrumbBar::beginEdit(bool selectAll) {
  ensureCompleter();
  edit_->setGeometry(rect().adjusted(2, 2, -2, -2));
  // The trailing slash lets the user keep typing deeper right away (and feeds the completer).
  edit_->setText(current_ == QLatin1String("/") ? current_ : current_ + QLatin1Char('/'));
  markInvalid(false);
  edit_->show();
  edit_->raise();
  edit_->setFocus();
  if (selectAll) {
    edit_->selectAll();
  } else {
    edit_->deselect();
    edit_->end(false);
  }
}

void BreadcrumbBar::markInvalid(bool bad) {
  edit_->setStyleSheet(bad ? QStringLiteral("QLineEdit{border-color:#E06C75;}") : QString());
}

void BreadcrumbBar::commitEdit() {
  QString t = edit_->text().trimmed();
  if (t.isEmpty()) {
    return;
  }
  if (t.startsWith(QLatin1Char('~'))) {
    t = QDir::homePath() + t.mid(1);
  } else if (QDir::isRelativePath(t)) {
    t = current_ + QLatin1Char('/') + t;
  }
  t = resolveCase(QDir::cleanPath(t)); // регистр подбирается под реальные имена
  if (!QFileInfo(t).isDir()) {
    markInvalid(true); // остаёмся в режиме ввода
    return;
  }
  edit_->hide();
  emit pathActivated(t);
  emit editFinished();
}

void BreadcrumbBar::cancelEdit() {
  edit_->hide();
  emit editFinished();
}

// Перебор вариантов по Tab (вперёд) и Shift+Tab (назад).
// Список строится по тому, что пользователь НАБРАЛ; подстановка выбранного имени
// программная (setText), поэтому список не пересчитывается и перебор идёт по кругу.
void BreadcrumbBar::cycleCompletion(int step) {
  QAbstractItemView *pop = completer_->popup();
  int row = -1;
  if (pop->isVisible()) {
    row = pop->currentIndex().isValid() ? pop->currentIndex().row() : -1;
  } else {
    completer_->setCompletionPrefix(edit_->text());
    if (completer_->completionCount() == 0) {
      return;
    }
    completer_->complete();
  }
  const int n = completer_->completionCount();
  if (n == 0) {
    return;
  }
  if (row < 0) {
    row = step > 0 ? 0 : n - 1; // первый Tab — первый вариант, Shift+Tab — последний
  } else {
    row = ((row + step) % n + n) % n;
  }
  completer_->setCurrentRow(row);
  pop->setCurrentIndex(completer_->currentIndex());

  QString text = completer_->currentCompletion();
  if (!text.startsWith(QLatin1Char('/'))) {
    // Страховка: если модель вернула только имя, достраиваем каталог из набранного префикса.
    const QString typed = completer_->completionPrefix();
    text = typed.left(typed.lastIndexOf(QLatin1Char('/')) + 1) + text;
  }
  if (!text.endsWith(QLatin1Char('/'))) {
    text += QLatin1Char('/'); // сразу можно идти глубже следующим Tab
  }
  edit_->setText(text);
}

bool BreadcrumbBar::eventFilter(QObject *o, QEvent *e) {
  const bool onPopup = completer_ != nullptr && o == completer_->popup();
  if (o == edit_ || onPopup) {
    // Глобальный шорткат Tab (переключение панелей) иначе перехватит клавишу раньше нас:
    // сообщаем Qt, что Tab/Shift+Tab обрабатывает это поле.
    if (e->type() == QEvent::ShortcutOverride) {
      const int key = static_cast<QKeyEvent *>(e)->key();
      if (key == Qt::Key_Tab || key == Qt::Key_Backtab) {
        e->accept();
        return true;
      }
    }
    if (e->type() == QEvent::KeyPress) {
      const int key = static_cast<QKeyEvent *>(e)->key();
      if (key == Qt::Key_Tab) {
        cycleCompletion(1);
        return true;
      }
      if (key == Qt::Key_Backtab) {
        cycleCompletion(-1);
        return true;
      }
      if (onPopup && (key == Qt::Key_Return || key == Qt::Key_Enter)) {
        completer_->popup()->hide(); // Enter сразу переходит, без второго нажатия
        commitEdit();
        return true;
      }
      if (o == edit_ && key == Qt::Key_Escape) {
        cancelEdit();
        return true;
      }
    }
  }
  // Потеря фокуса прячет поле, но не когда фокус ушёл в popup автодополнения.
  if (o == edit_ && e->type() == QEvent::FocusOut &&
      static_cast<QFocusEvent *>(e)->reason() != Qt::PopupFocusReason) {
    edit_->hide();
  }
  return QWidget::eventFilter(o, e);
}

// Идём от последнего сегмента к первому, пока помещаемся. Хвост пути важнее
// корня, поэтому режем слева и рисуем «…».
void BreadcrumbBar::relayout() {
  segs_.clear();
  truncated_ = false;
  const QFontMetrics fm(font());
  const int avail = width() - 2 * kPadX;
  const int count = static_cast<int>(labels_.size());
  int used = 0;
  int first = count;
  for (int i = count - 1; i >= 0; --i) {
    const int w = fm.horizontalAdvance(labels_[i]) + 2 * kPadX + (i != 0 ? kSepW : 0);
    if (used + w > avail && first != count) {
      truncated_ = true;
      break;
    }
    used += w;
    first = i;
  }
  int x = kPadX;
  if (truncated_) {
    x += fm.horizontalAdvance(QStringLiteral("…")) + kSepW;
  }
  for (int i = first; i < count; ++i) {
    const int w = fm.horizontalAdvance(labels_[i]) + 2 * kPadX;
    segs_.push_back({labels_[i], paths_[i], QRect(x, 2, w, height() - 4)});
    x += w + kSepW;
  }
}

void BreadcrumbBar::resizeEvent(QResizeEvent *) {
  relayout();
  if (edit_->isVisible()) {
    edit_->setGeometry(rect().adjusted(2, 2, -2, -2));
  }
}

int BreadcrumbBar::hitTest(const QPoint &pt) const {
  for (int i = 0; i < static_cast<int>(segs_.size()); ++i) {
    if (segs_[i].rect.contains(pt)) {
      return i;
    }
  }
  return -1;
}

void BreadcrumbBar::paintEvent(QPaintEvent *) {
  using namespace mango::theme;
  QPainter p(this);
  p.setRenderHint(QPainter::Antialiasing);
  if (truncated_) {
    p.setPen(textDim);
    p.drawText(QRect(kPadX, 0, 20, height()), Qt::AlignVCenter, QStringLiteral("…"));
  }
  const int n = static_cast<int>(segs_.size());
  for (int i = 0; i < n; ++i) {
    const bool last = i == n - 1;
    if (i == hover_) {
      p.setPen(Qt::NoPen);
      p.setBrush(elevated);
      p.drawRoundedRect(segs_[i].rect, metrics::radiusSmall, metrics::radiusSmall);
    }
    p.setPen(last ? accent : text);
    p.drawText(segs_[i].rect, Qt::AlignCenter, segs_[i].label);
    if (!last) {
      p.setPen(textDim);
      p.drawText(QRect(segs_[i].rect.right(), 0, kSepW, height()), Qt::AlignCenter,
                 QStringLiteral("›"));
    }
  }
}

void BreadcrumbBar::mouseMoveEvent(QMouseEvent *e) {
  const int h = hitTest(e->position().toPoint());
  if (h != hover_) {
    hover_ = h;
    setCursor(h < 0 ? Qt::IBeamCursor : Qt::PointingHandCursor); // пустое место = ввод текста
    update();
  }
}

void BreadcrumbBar::leaveEvent(QEvent *) {
  hover_ = -1;
  update();
}

void BreadcrumbBar::showSegmentMenu(const QString &path, const QPoint &global) {
  QMenu menu(this);
  QAction *tab = menu.addAction(QCoreApplication::translate("FileSystemPane", "Open in new tab"));
  QAction *pane = menu.addAction(QCoreApplication::translate("FileSystemPane", "Open in other pane"));
  const QAction *chosen = menu.exec(global);
  if (chosen == tab) {
    emit openInNewTabRequested(path);
  } else if (chosen == pane) {
    emit openInOtherPaneRequested(path);
  }
}

void BreadcrumbBar::mousePressEvent(QMouseEvent *e) {
  const int h = hitTest(e->position().toPoint());
  if (e->button() == Qt::LeftButton && h >= 0) {
    emit pathActivated(segs_[h].path);
  } else if (e->button() == Qt::RightButton && h >= 0) {
    showSegmentMenu(segs_[h].path, e->globalPosition().toPoint());
  } else {
    beginEdit(false); // click on empty space or right button on empty space: the path is not selected
  }
}

// isHidden(), not isVisible(): the answer must not change when the whole bar is hidden for a moment.
bool BreadcrumbBar::editing() const { return !edit_->isHidden(); }
