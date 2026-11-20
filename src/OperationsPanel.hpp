#pragma once
#include "OperationQueue.hpp"
#include <QFrame>
#include <QHash>
#include <QList>

class OpRow;
class QLabel;
class QPushButton;
class QTimer;
class QVBoxLayout;

// Компактная inline-панель: одна текущая операция + кнопка «Очередь · N».
// Наведение на кнопку открывает окошко со всей очередью (отмена/пауза любой задачи).
class OperationsPanel : public QFrame {
  Q_OBJECT
public:
  explicit OperationsPanel(OperationQueue *queue, QWidget *parent = nullptr);

protected:
  bool eventFilter(QObject *, QEvent *) override;

private:
  void sync();
  void animateIn();
  void ensurePopup();
  void syncRows(const QList<OperationQueue::JobInfo> &infos);
  void showPopup();
  void reposition();

  OperationQueue *queue_;
  OpRow *main_;
  QPushButton *badge_;
  QFrame *popup_ = nullptr;
  QVBoxLayout *popupRows_ = nullptr;
  QLabel *more_ = nullptr;
  QTimer *hideTimer_;
  QHash<int, OpRow *> byId_;
};