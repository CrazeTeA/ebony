#pragma once
#include <QByteArray>
#include <QDateTime>
#include <QHash>
#include <QList>
#include <QObject>
#include <QString>
#include <QStringList>
#include <atomic>
#include <condition_variable>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <stop_token>
#include <thread>

// Очередь файловых операций. Один фоновый поток (std::jthread) выполняет задачи по порядку;
// GUI-поток только ставит задачи и получает прогресс (queued-вызовами, не чаще ~10 раз/с).
class OperationQueue : public QObject {
  Q_OBJECT
public:
  // Archive — внешняя программа (архиватор), см. Command.
  enum class Kind { Copy, Move, Delete, Symlink, Archive };
  enum class State { Queued, Scanning, Running, Paused, Done, Failed, Cancelled };
  // Что делать, если в папке назначения уже есть файл с таким именем.
  // KeepBoth — молча взять свободное имя (name_copy.ext), как при перетаскивании.
  // Ask — спросить пользователя по каждому файлу (Replace / Skip / Keep both), как при вставке.
  enum class ConflictPolicy { KeepBoth, Ask };
  enum class Answer { Replace, Skip, KeepBoth };

  // Вопрос о конфликте, ожидающий ответа (active = true, пока рабочий поток ждёт).
  struct Conflict {
    bool active = false;
    QString name;
    QString srcPath;
    QString dstPath;
    qint64 srcSize = 0;
    qint64 dstSize = 0;
    QDateTime srcTime;
    QDateTime dstTime;
  };

  // Внешняя программа, которую запускает рабочий поток (архиваторы). Прогресс считается по байтам,
  // прочитанным процессом: measure — пути, чей суммарный размер ожидается на входе программы.
  struct Command {
    QString program;
    QStringList args;
    QString workDir;
    QString stdoutFile; // вывод программы пишется в этот файл (одиночные .gz/.xz/...)
    QStringList measure;
    QString makeDir;    // создать перед запуском
    QString partial;    // временный файл: при успехе переименовывается в renameTo, иначе удаляется
    QString renameTo;
    QString freshDir;   // папка, созданная этой задачей: при ошибке или отмене удаляется
    QString failName;
    QString title, okText, failText;
    int maxOkCode = 0;  // 7z и unrar возвращают 1 при предупреждениях
    bool silent = false; // без сообщения об успехе
    bool percent = false; // программа печатает "NN%" (7z -bsp1): прогресс берётся из её вывода
    // Не пустой: программа запускается в псевдотерминале и получает пароль в ответ на запрос.
    // В аргументах командной строки пароля нет, поэтому в `ps` его не видно.
    QByteArray password;
    bool askPassword = false; // ошибка из-за пароля помечает задачу как passwordNeeded
    std::function<void(bool ok, bool needPassword)> finish; // в GUI-потоке после завершения
  };

  struct JobInfo {
    int id = 0;
    Kind kind = Kind::Copy;
    State state = State::Queued;
    ConflictPolicy policy = ConflictPolicy::Ask;
    QString title;   // "Copying: report.pdf → Documents"
    QString dstName; // имя папки назначения (для сообщения об успехе)
    QString current; // имя обрабатываемого файла
    qint64 done = 0; // байты (Copy/Move/Archive) или элементы (Delete/Symlink)
    qint64 total = 0;
    double speed = 0.0; // байт/с, сглаженная
    qint64 etaSec = -1; // -1 = неизвестно
    int errors = 0;
    QString firstError;
    int itemsDone = 0; // обработанные элементы верхнего уровня
    int renamed = 0;   // файлы, сохранённые под другим именем (name_copy)
    int replaced = 0;
    int skipped = 0;
    QString okText, failText; // для Archive
    bool silent = false;
    bool passwordNeeded = false; // архив зашифрован (или пароль не подошёл)
    Conflict conflict; // не пусто, пока задача ждёт ответа

    bool isBytes() const { return kind == Kind::Copy || kind == Kind::Move || kind == Kind::Archive; }
    bool finished() const {
      return state == State::Done || state == State::Failed || state == State::Cancelled;
    }
  };

  // Снимок прогресса, который рабочий поток отправляет в GUI.
  struct Progress {
    State state = State::Queued;
    qint64 done = 0;
    qint64 total = 0;
    double speed = 0.0;
    qint64 eta = -1;
    QString current;
    int errors = 0;
    QString firstError;
    int items = 0;
    int renamed = 0;
    int replaced = 0;
    int skipped = 0;
    bool needPassword = false;
  };

  explicit OperationQueue(QObject *parent = nullptr);
  ~OperationQueue() override;

  // sources — абсолютные пути; dstDir нужен для Copy/Move/Symlink (для Delete пустой).
  int enqueue(Kind kind, const QStringList &sources, const QString &dstDir,
              ConflictPolicy policy = ConflictPolicy::Ask);
  // Запуск внешней программы (Kind::Archive).
  int enqueueCommand(const Command &cmd);
  void pause(int id);
  void resume(int id);
  void cancel(int id);
  void dismiss(int id); // убрать завершённую задачу из списка

  // Ответ на вопрос о конфликте (после сигнала changed(), где у задачи conflict.active == true).
  void resolveConflict(int id, Answer answer, bool applyToAll);
  // Включается интерфейсом, который умеет показывать вопрос. Без него Ask ведёт себя как KeepBoth,
  // чтобы фоновая задача не повисла в ожидании ответа, которого никто не даст.
  void setInteractive(bool on) { interactive_ = on; }

  QList<JobInfo> jobs() const { return infos_; }
  bool hasActive() const;

signals:
  void changed();
  void jobFinished(const OperationQueue::JobInfo &info, const QString &summary);

private:
  struct Job;
  class Runner;
  void threadMain(std::stop_token st);
  void apply(int id, const Progress &p);
  void finishJob(int id, const Progress &p);
  void setConflict(int id, const Conflict &c);
  JobInfo *find(int id);
  static QString summaryFor(const JobInfo &i);

  QList<JobInfo> infos_;
  QHash<int, std::shared_ptr<Job>> jobs_;
  std::deque<std::shared_ptr<Job>> pending_;
  std::mutex mu_;
  std::condition_variable_any cv_;
  int nextId_ = 1;
  std::atomic<bool> interactive_{false};
  std::jthread thread_; // объявлен последним: уничтожается первым (stop + join)
};