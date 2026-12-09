// src/CommandPalette.cpp
#include "CommandPalette.hpp"
#include <QEvent>
#include <QKeyEvent>
#include <QLineEdit>
#include <QListWidget>
#include <QVBoxLayout>
#include <algorithm>
#include "Anim.hpp"

CommandPalette::CommandPalette(QWidget *host) : QFrame(host) {
  setObjectName(QStringLiteral("Overlay"));
  auto *l = new QVBoxLayout(this);
  l->setContentsMargins(8, 8, 8, 8);
  input_ = new QLineEdit(this);
  input_->setPlaceholderText(tr("Type a command…"));
  list_ = new QListWidget(this);
  list_->setFocusPolicy(Qt::NoFocus);
  l->addWidget(input_); l->addWidget(list_);
  input_->installEventFilter(this);
  host->installEventFilter(this);   // следим за resize хоста для центрирования
  connect(input_, &QLineEdit::textChanged, this, &CommandPalette::refilter);
  connect(list_, &QListWidget::itemActivated, this, [this](QListWidgetItem *) { execute(list_->currentRow()); });
  hide();
}

void CommandPalette::registerCommand(Command c) { cmds_.push_back(std::move(c)); }

void CommandPalette::clearCommands(const QString &prefix) {
  std::erase_if(cmds_, [&](const Command &c) { return c.id.startsWith(prefix); });
}

int CommandPalette::fuzzyScore(QStringView pat, QStringView cand) {
  if (pat.isEmpty()) return 0;
  int score = 0, ci = 0, streak = 0;
  for (const QChar pc : pat) {
    bool found = false;
    for (; ci < cand.size(); ++ci) {
      if (cand[ci].toLower() != pc.toLower()) { streak = 0; continue; }
      score += 10 + streak * 5;                                   // подряд идущие символы
      if (ci == 0 || !cand[ci - 1].isLetterOrNumber()) score += 15; // начало слова
      if (cand[ci] == pc) score += 1;                              // точный регистр
      ++streak; ++ci; found = true; break;
    }
    if (!found) return -1;
  }
  return score - int(cand.size() - pat.size());                    // штраф за длину
}

void CommandPalette::refilter() {
  struct Hit { int idx, score; };
  std::vector<Hit> hits;
  const QString q = input_->text().trimmed();
  for (int i = 0; i < int(cmds_.size()); ++i)
    if (const int s = fuzzyScore(q, cmds_[i].title); s >= 0) hits.push_back({i, s});
  std::stable_sort(hits.begin(), hits.end(), [](auto a, auto b) { return a.score > b.score; });
  list_->clear(); shown_.clear();
  for (const auto &h : hits) {
    const auto &c = cmds_[h.idx];
    list_->addItem(c.hint.isEmpty() ? c.title : c.title + QStringLiteral("    ") + c.hint);
    shown_.push_back(h.idx);
  }
  if (list_->count()) list_->setCurrentRow(0);
}

void CommandPalette::reposition() {
  auto *h = parentWidget();
  const int w = std::clamp(h->width() - 32, 260, 560);
  const int hh = std::min(360, h->height() - 32);
  setGeometry((h->width() - w) / 2, std::max(16, h->height() / 6), w, hh);
}

void CommandPalette::openPalette() {
  const bool wasHidden = not isVisible();
  mango::anim::cancel(this); // a fade-out that is still running
  reposition(); input_->clear(); refilter(); raise(); show();
  if (wasHidden) mango::anim::appear(this);
  input_->setFocus();
}
void CommandPalette::closePalette() {
  mango::anim::disappear(this, [this] { hide(); });
  if (auto *w = parentWidget()) w->setFocus();
}

void CommandPalette::execute(int row) {
  if (row < 0 || row >= int(shown_.size())) return;
  auto fn = cmds_[shown_[row]].run;      // копия: команда может менять список
  closePalette();
  if (fn) fn();
}

bool CommandPalette::eventFilter(QObject *o, QEvent *e) {
  if (o == parentWidget() && e->type() == QEvent::Resize && isVisible()) reposition();
  if (o == input_ && e->type() == QEvent::KeyPress) {
    const int k = static_cast<QKeyEvent *>(e)->key();
    const int n = list_->count();
    switch (k) {
    case Qt::Key_Escape: closePalette(); return true;
    case Qt::Key_Down: if (n) list_->setCurrentRow((list_->currentRow() + 1) % n); return true;
    case Qt::Key_Up: if (n) list_->setCurrentRow((list_->currentRow() + n - 1) % n); return true;
    case Qt::Key_Return: case Qt::Key_Enter: execute(list_->currentRow()); return true;
    default: break;
    }
  }
  return QFrame::eventFilter(o, e);
}