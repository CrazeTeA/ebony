// src/CommandPalette.hpp
#pragma once
#include <QFrame>
#include <functional>
#include <vector>

class QLineEdit; class QListWidget;

class CommandPalette : public QFrame {
  Q_OBJECT
public:
  struct Command {
    QString id, title, hint;           // hint: шорткат или категория
    std::function<void()> run;
  };
  explicit CommandPalette(QWidget *hostWindow);
  void registerCommand(Command c);
  void clearCommands(const QString &idPrefix);   // для динамических (закладки/recent)
  void openPalette();
  void closePalette();

  // Fuzzy: подпоследовательность с бонусами. Вернёт <0, если нет совпадения.
  static int fuzzyScore(QStringView pattern, QStringView candidate);
protected:
  bool eventFilter(QObject *, QEvent *) override;
private:
  void refilter();
  void execute(int row);
  void reposition();
  std::vector<Command> cmds_;
  std::vector<int> shown_;      // индексы в cmds_ в порядке показа
  QLineEdit *input_; QListWidget *list_;
};