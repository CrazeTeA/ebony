#include "SearchResults.hpp"
#include "Icons.hpp"
#include "Theme.hpp"
#include <QFileInfo>
#include <QFontMetrics>
#include <QPainter>
#include <QStyle>
#include <algorithm>

int ResultModel::rowCount(const QModelIndex &parent) const {
  return parent.isValid() ? 0 : static_cast<int>(items_.size());
}

QVariant ResultModel::data(const QModelIndex &idx, int role) const {
  if (!idx.isValid() || idx.row() < 0 || idx.row() >= rowCount()) {
    return {};
  }
  const mango::search::Result &r = items_[static_cast<std::size_t>(idx.row())];
  switch (role) {
  case Qt::DisplayRole: return r.name;
  case PathRole: return r.path;
  case DirRole: return r.dir;
  case IsDirRole: return r.isDir;
  default: return {};
  }
}

void ResultModel::setItems(std::vector<mango::search::Result> items) {
  beginResetModel();
  items_ = std::move(items);
  endResetModel();
}

int ResultModel::rowOfPath(const QString &path) const {
  for (std::size_t i = 0; i < items_.size(); ++i) {
    if (items_[i].path == path) {
      return static_cast<int>(i);
    }
  }
  return -1;
}

void ResultDelegate::setQuery(const QString &query) { tokens_ = query.split(QLatin1Char(' '), Qt::SkipEmptyParts); }

QSize ResultDelegate::sizeHint(const QStyleOptionViewItem &o, const QModelIndex &) const {
  return {o.rect.width(), mango::theme::metrics::rowHeight};
}

// Matched letters: every query word as a substring if possible, otherwise letter by letter.
QList<bool> ResultDelegate::highlightMask(const QString &name) const {
  QList<bool> mask(name.size(), false);
  for (const QString &tok : tokens_) {
    const qsizetype p = name.indexOf(tok, 0, Qt::CaseInsensitive);
    if (p >= 0) {
      for (qsizetype i = p; i < p + tok.size(); ++i) {
        mask[i] = true;
      }
      continue;
    }
    qsizetype from = 0;
    for (const QChar ch : tok) {
      const qsizetype q = name.indexOf(ch, from, Qt::CaseInsensitive);
      if (q < 0) {
        break;
      }
      mask[q] = true;
      from = q + 1;
    }
  }
  return mask;
}

void ResultDelegate::paint(QPainter *p, const QStyleOptionViewItem &o, const QModelIndex &idx) const {
  using namespace mango::theme;
  p->save();
  p->setRenderHint(QPainter::Antialiasing);
  const QRect r = o.rect.adjusted(2, 1, -2, -1);
  const bool sel = (o.state & QStyle::State_Selected) != 0;
  const bool hov = (o.state & QStyle::State_MouseOver) != 0;
  if (sel || hov) {
    p->setPen(Qt::NoPen);
    p->setBrush(elevated);
    p->drawRoundedRect(r, metrics::radiusSmall, metrics::radiusSmall);
  }
  if (sel) {
    p->setBrush(accent);
    p->drawRoundedRect(QRect(r.left(), r.top() + 4, 2, r.height() - 8), 1, 1);
  }
  const QString name = idx.data(Qt::DisplayRole).toString();
  const QString dir = idx.data(ResultModel::DirRole).toString();
  const bool isDir = idx.data(ResultModel::IsDirRole).toBool();
  const QRect icr(r.left() + 8, r.top() + (r.height() - 16) / 2, 16, 16);
  mango::icons::paint(p, isDir ? mango::icons::Kind::Folder : mango::icons::kindForSuffix(QFileInfo(name).suffix().toLower()),
                      icr);

  const QFont normal = p->font();
  QFont bold = normal;
  bold.setBold(true);
  const QFontMetrics fm(normal);
  const int textLeft = icr.right() + 8;
  const int right = r.right() - 8;
  const int avail = right - textLeft;
  const int nameW = fm.horizontalAdvance(name);
  // The folder gets what the name does not need, but at least a third of the row.
  const int dirW = dir.isEmpty() ? 0 : std::min(fm.horizontalAdvance(dir), std::max(avail / 3, avail - nameW - 16));
  const int nameAvail = avail - dirW - (dirW > 0 ? 12 : 0);

  if (nameW > nameAvail) { // too long: elide, no highlighting
    p->setPen(text);
    p->drawText(QRect(textLeft, r.top(), nameAvail, r.height()), Qt::AlignVCenter | Qt::AlignLeft,
                fm.elidedText(name, Qt::ElideMiddle, nameAvail));
  } else {
    const QList<bool> mask = highlightMask(name);
    int x = textLeft;
    qsizetype i = 0;
    while (i < name.size()) {
      qsizetype j = i;
      const bool hl = mask[i];
      while (j < name.size() && mask[j] == hl) {
        ++j;
      }
      const QString seg = name.mid(i, j - i);
      p->setFont(hl ? bold : normal);
      p->setPen(hl ? accent : text);
      const int w = p->fontMetrics().horizontalAdvance(seg);
      p->drawText(QRect(x, r.top(), w + 2, r.height()), Qt::AlignVCenter | Qt::AlignLeft, seg);
      x += w;
      i = j;
    }
    p->setFont(normal);
  }
  if (dirW > 0) {
    p->setPen(textDim);
    p->drawText(QRect(right - dirW, r.top(), dirW, r.height()), Qt::AlignVCenter | Qt::AlignRight,
                fm.elidedText(dir, Qt::ElideLeft, dirW));
  }
  p->restore();
}