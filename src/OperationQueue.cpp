#include "OperationQueue.hpp"
#include "FileOps.hpp"
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QMetaObject>
#include <algorithm>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <condition_variable>
#include <cstring>
#include <filesystem>
#include <mutex>
#include <optional>
#include <vector>
#include <fcntl.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>
#include <QStandardPaths>
#include <poll.h>
#include <signal.h>
#include <cstdlib>
#include <spawn.h>
#include <sys/wait.h>
extern char **environ;

namespace {
using Clock = std::chrono::steady_clock;
using Kind = OperationQueue::Kind;

QByteArray enc(const QString &p) { return QFile::encodeName(p); }
QString errText(int e) { return QString::fromLocal8Bit(std::strerror(e)); }

QString verb(Kind k) {
  switch (k) {
  case Kind::Copy: return QStringLiteral("Copying");
  case Kind::Move: return QStringLiteral("Moving");
  case Kind::Delete: return QStringLiteral("Deleting");
  case Kind::Symlink: return QStringLiteral("Linking");
  case Kind::Archive: return QStringLiteral("Archiving");
  }
  return {};
}

QString pastVerb(Kind k) {
  switch (k) {
  case Kind::Copy: return QStringLiteral("Copied");
  case Kind::Move: return QStringLiteral("Moved");
  case Kind::Delete: return QStringLiteral("Deleted");
  case Kind::Symlink: return QStringLiteral("Linked");
  case Kind::Archive: return QStringLiteral("Archived");
  }
  return {};
}

QString itemsText(qint64 n) { return n == 1 ? QStringLiteral("1 item") : QStringLiteral("%1 items").arg(n); }

QString folderName(const QString &dir) {
  const QString n = QFileInfo(dir).fileName();
  return n.isEmpty() ? dir : n;
}

QString makeTitle(Kind k, const QStringList &src, const QString &dst) {
  const QString what = src.size() == 1 ? QFileInfo(src.first()).fileName() : itemsText(src.size());
  QString t = QStringLiteral("%1: %2").arg(verb(k), what);
  if (!dst.isEmpty()) {
    t += QStringLiteral(" → ") + folderName(dst);
  }
  return t;
}

// Папку нельзя копировать/переносить внутрь самой себя.
bool intoSelf(const QString &src, const QString &dstDir) {
  const QFileInfo sfi(src);
  if (!sfi.isDir() || sfi.isSymLink()) {
    return false;
  }
  const QString cs = sfi.canonicalFilePath();
  const QString cd = QFileInfo(dstDir).canonicalFilePath();
  const QString prefix = cs + QLatin1Char('/');
  return cd == cs || cd.startsWith(prefix);
}

// Существует ли путь (битая ссылка тоже занимает имя).
bool taken(const QString &p) {
  struct stat sb {};
  return ::lstat(enc(p).constData(), &sb) == 0;
}

// Настоящая папка (ссылка на папку — не папка).
bool isRealDir(const QString &p) {
  struct stat sb {};
  return ::lstat(enc(p).constData(), &sb) == 0 && S_ISDIR(sb.st_mode);
}

bool sameFile(const QString &a, const QString &b) {
  struct stat sa {};
  struct stat sbb {};
  return ::lstat(enc(a).constData(), &sa) == 0 && ::lstat(enc(b).constData(), &sbb) == 0 &&
         sa.st_dev == sbb.st_dev && sa.st_ino == sbb.st_ino;
}

const QDir::Filters kAll = QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Hidden | QDir::System;
} // namespace

struct OperationQueue::Job {
  int id = 0;
  Kind kind = Kind::Copy;
  ConflictPolicy policy = ConflictPolicy::Ask;
  QStringList sources;
  QString dst;
  Command cmd;
  std::atomic<bool> cancel{false};
  std::atomic<bool> pause{false};
  std::mutex m; // защищает answerReady/applyAll/answer и служит для cv
  std::condition_variable_any cv;
  bool answerReady = false;
  bool applyAll = false;
  Answer answer = Answer::Skip;
};

// Выполняет одну задачу в рабочем потоке. Никаких обращений к виджетам:
// прогресс уходит в GUI через QMetaObject::invokeMethod (queued).
class OperationQueue::Runner {
public:
    // ---- внешняя программа (архиваторы) ----

  // Сколько байт прочитал процесс (rchar в /proc/<pid>/io); -1 = недоступно.
  static qint64 procRead(pid_t pid) {
    QFile f(QStringLiteral("/proc/%1/io").arg(pid));
    if (!f.open(QIODevice::ReadOnly)) {
      return -1;
    }
    const QList<QByteArray> lines = f.readAll().split('\n');
    for (const QByteArray &l : lines) {
      if (l.startsWith("rchar:")) {
        return l.mid(6).trimmed().toLongLong();
      }
    }
    return -1;
  }

  // Последний "NN%" в выводе программы (7z -bsp1); -1 = нет.
  static int lastPercent(const QByteArray &out) {
    for (qsizetype k = out.size() - 1; k > 0; --k) {
      if (out[k] != '%') {
        continue;
      }
      qsizetype s = k;
      while (s > 0 && out[s - 1] >= '0' && out[s - 1] <= '9') {
        --s;
      }
      if (s < k && k - s <= 3) {
        return out.mid(s, k - s).toInt();
      }
    }
    return -1;
  }

  // Самая полезная строка вывода программы: первая с "error" с конца, иначе последняя непустая.
  static QString errorLine(const QByteArray &out) {
    const QStringList lines = QString::fromUtf8(out).split(QLatin1Char('\n'), Qt::SkipEmptyParts);
    for (auto it = lines.crbegin(); it != lines.crend(); ++it) {
      if (it->contains(QLatin1String("rror"), Qt::CaseInsensitive)) {
        return it->trimmed();
      }
    }
    return lines.isEmpty() ? QString() : lines.last().trimmed();
  }

  void failRaw(const QString &msg) {
    ++errors_;
    if (firstError_.isEmpty()) {
      firstError_ = msg;
    }
  }

    void doCommand() {
    Command &c = job_.cmd;
    struct Wipe { // пароль не должен жить в памяти дольше задачи
      QByteArray &b;
      ~Wipe() {
        b.fill('\0');
        b.clear();
      }
    } wipe{c.password};

    for (const QString &p : c.measure) {
      total_ += treeSize(p);
      if (!alive()) {
        return;
      }
    }
    state_ = State::Running;
    speedT_ = Clock::now();
    speedBytes_ = 0;
    avgSpeed_ = true;
    runStart_ = Clock::now();
    post(true);

    const QString exe = QStandardPaths::findExecutable(c.program);
    if (exe.isEmpty()) {
      failRaw(QStringLiteral("%1 is not installed").arg(c.program));
      return;
    }
    if (!c.makeDir.isEmpty() && !QDir().mkpath(c.makeDir)) {
      failRaw(QStringLiteral("cannot create the folder"));
      return;
    }
    if (!c.partial.isEmpty()) {
      ::unlink(enc(c.partial).constData()); // остаток прерванной работы: 7z и zip дописали бы в него
    }

    std::vector<QByteArray> store; // argv[0] и аргументы в системной кодировке
    store.push_back(enc(c.program));
    for (const QString &a : c.args) {
      store.push_back(enc(a));
    }
    std::vector<char *> argv;
    for (QByteArray &b : store) {
      argv.push_back(b.data());
    }
    argv.push_back(nullptr);

    // С паролем программа получает псевдотерминал: запрос пароля читается с него, а не из аргументов.
    const bool pty = !c.password.isEmpty();
    int master = -1;
    int fds[2] = {-1, -1};
    char slave[128] = {};
    if (pty) {
      master = ::posix_openpt(O_RDWR | O_NOCTTY | O_CLOEXEC);
      if (master < 0 || ::grantpt(master) != 0 || ::unlockpt(master) != 0 ||
          ::ptsname_r(master, slave, sizeof slave) != 0) {
        const int e = errno;
        if (master >= 0) {
          ::close(master);
        }
        failRaw(errText(e));
        return;
      }
    } else if (::pipe2(fds, O_CLOEXEC) != 0) {
      failRaw(errText(errno));
      return;
    }

    posix_spawn_file_actions_t fa;
    posix_spawnattr_t attr;
    posix_spawn_file_actions_init(&fa);
    posix_spawnattr_init(&attr);
    if (pty) {
      // Новая сессия; открытие slave без O_NOCTTY делает его управляющим терминалом.
      posix_spawn_file_actions_addopen(&fa, 0, slave, O_RDWR, 0);
      posix_spawn_file_actions_adddup2(&fa, 0, 1);
      posix_spawn_file_actions_adddup2(&fa, 0, 2);
      posix_spawnattr_setflags(&attr, POSIX_SPAWN_SETSID);
    } else {
      posix_spawn_file_actions_addopen(&fa, 0, "/dev/null", O_RDONLY, 0);
      if (c.stdoutFile.isEmpty()) {
        posix_spawn_file_actions_adddup2(&fa, fds[1], 1);
      } else {
        posix_spawn_file_actions_addopen(&fa, 1, enc(c.stdoutFile).constData(), O_WRONLY | O_CREAT | O_TRUNC, 0644);
      }
      posix_spawn_file_actions_adddup2(&fa, fds[1], 2);
      posix_spawnattr_setpgroup(&attr, 0); // своя группа: сигналы достанутся и дочерним (tar -> xz)
      posix_spawnattr_setflags(&attr, POSIX_SPAWN_SETPGROUP);
    }
    if (!c.workDir.isEmpty()) {
      posix_spawn_file_actions_addchdir_np(&fa, enc(c.workDir).constData());
    }
    pid_t pid = 0;
    const int rc = ::posix_spawn(&pid, enc(exe).constData(), &fa, &attr, argv.data(), environ);
    posix_spawn_file_actions_destroy(&fa);
    posix_spawnattr_destroy(&attr);
    if (!pty) {
      ::close(fds[1]);
    }
    const int rd = pty ? master : fds[0];
    if (rc != 0) {
      ::close(rd);
      failRaw(errText(rc));
      return;
    }
    ::fcntl(rd, F_SETFL, O_NONBLOCK);

    QByteArray tail;  // хвост вывода программы: из него берётся текст ошибки и процент
    QByteArray fresh; // вывод после последнего ответа на запрос пароля
    int answers = 0;
    bool promptSeen = false;
    Clock::time_point answerAt;
    const auto drain = [&] {
      char buf[4096];
      ssize_t n = 0;
      while ((n = ::read(rd, buf, sizeof buf)) > 0) {
        tail.append(buf, static_cast<qsizetype>(n));
        if (tail.size() > 8192) {
          tail.remove(0, tail.size() - 4096);
        }
        if (pty) {
          fresh.append(buf, static_cast<qsizetype>(n));
        }
      }
      if (pty && answers < 4 && !promptSeen && !fresh.isEmpty()) {
        const QByteArray low = fresh.toLower();
        if (low.contains("enter password") || low.contains("verify password") || low.contains("re-enter password") ||
            low.contains("reenter password")) {
          promptSeen = true; // отвечаем чуть позже: программа ещё переключает терминал, а это сбрасывает ввод
          answerAt = Clock::now() + std::chrono::milliseconds(150);
            } else if (fresh.size() > 4096) {
              fresh.remove(0, fresh.size() - 1024);
            }
      }
    };

    bool paused = false;
    Clock::time_point pauseT;
    bool killed = false;
    int status = 0;
    while (true) {
      if (!killed && (job_.cancel.load() || st_.stop_requested())) {
        ::kill(-pid, SIGTERM);
        ::kill(-pid, SIGCONT); // остановленный процесс иначе не увидит SIGTERM
        killed = true;
      }
      const bool wantPause = job_.pause.load();
      if (!killed && wantPause != paused) {
        ::kill(-pid, wantPause ? SIGSTOP : SIGCONT);
        paused = wantPause;
        if (paused) {
          pauseT = Clock::now();
        } else { // после паузы скорость считаем заново
          pausedSec_ += std::chrono::duration<double>(Clock::now() - pauseT).count();
          speedT_ = Clock::now();
          speedBytes_ = done_;
          speed_ = 0.0;
        }
      }
      if (promptSeen && Clock::now() >= answerAt) {
        const QByteArray line = c.password + '\n';
        [[maybe_unused]] const ssize_t wr = ::write(master, line.constData(), static_cast<std::size_t>(line.size()));
        ++answers;
        promptSeen = false;
        fresh.clear();
      }
      pollfd pfd{rd, POLLIN, 0};
      if (::poll(&pfd, 1, 100) > 0) {
        drain();
      }
      const pid_t w = ::waitpid(pid, &status, WNOHANG);
      if (w == pid) {
        break;
      }
      if (w < 0 && errno != EINTR) {
        status = -1;
        break;
      }
      if (!paused && total_ > 0) {
        qint64 d = -1;
        if (c.percent) {
          const int pc = lastPercent(tail);
          if (pc >= 0) {
            d = total_ / 100 * pc;
          }
        } else {
          d = procRead(pid);
        }
        if (d >= 0) { // не назад, и не выше 99%: 100% покажет только завершение
          done_ = std::max(done_, std::min(d, total_ / 100 * 99));
        }
        post();
      }
    }
    drain();
    ::close(rd);
    if (pty) {
      tail.replace(c.password, "***"); // пароль не должен попасть в текст ошибки
    }
    if (qEnvironmentVariableIsSet("EBONY_DEBUG_ARCHIVE")) { // диагностика: запуск из терминала с этой переменной
      qWarning("archive: %s (pty=%d) status=%d\n%s", c.program.toLocal8Bit().constData(), pty ? 1 : 0, status,
               tail.constData());
    }

    bool ok = !killed && status != -1 && WIFEXITED(status) && WEXITSTATUS(status) <= c.maxOkCode;
    if (!ok && !killed) {
      if (c.askPassword) {
        const QByteArray low = tail.toLower();
        const bool wrong = low.contains("wrong password") || low.contains("incorrect password") ||
                           low.contains("password is incorrect");
        if (pty) { // пароль уже вводили: "Enter password" остаётся в выводе всегда и ничего не значит
          needPassword_ = wrong;
        } else {
          needPassword_ = wrong || low.contains("enter password") || low.contains("passphrase required") ||
                          low.contains("encrypted file") || low.contains("break signaled");
        }
      }
      const QString line = errorLine(tail);
      failRaw(needPassword_ ? QStringLiteral("password required or wrong")
                            : (line.isEmpty() ? QStringLiteral("exit code %1").arg(WIFEXITED(status) ? WEXITSTATUS(status) : -1)
                                              : line));
    }
    if (ok && !c.partial.isEmpty() && !c.renameTo.isEmpty() &&
        ::rename(enc(c.partial).constData(), enc(c.renameTo).constData()) != 0) {
      failRaw(errText(errno));
      ok = false;
    }
    if (!ok) { // отмена или ошибка: убираем недоделанное
      if (!c.partial.isEmpty()) {
        ::unlink(enc(c.partial).constData());
      }
      if (!c.freshDir.isEmpty()) {
        std::error_code ec;
        std::filesystem::remove_all(std::filesystem::path(enc(c.freshDir).constData()), ec);
      }
    } else {
      ++items_;
    }
  }

  Runner(OperationQueue *q, Job &job, std::stop_token st) : q_(q), job_(job), st_(st) {}

  void run() {
    if (job_.cancel.load()) { // отменена, пока ждала в очереди
      finish(State::Cancelled);
      return;
    }
    state_ = State::Scanning;
    post(true);
    switch (job_.kind) {
    case Kind::Copy: doCopyMove(false); break;
    case Kind::Move: doCopyMove(true); break;
    case Kind::Delete: doDelete(); break;
    case Kind::Symlink: doSymlink(); break;
    case Kind::Archive: doCommand(); break;
    }
    const bool cancelled = job_.cancel.load() || st_.stop_requested();
    finish(cancelled ? State::Cancelled : (errors_ > 0 ? State::Failed : State::Done));
  }

private:
  // Точка проверки между кусками: ждёт, пока задача на паузе; false = отмена/выход.
  bool alive() {
    if (job_.pause.load()) {
      std::unique_lock lk(job_.m);
      job_.cv.wait(lk, st_, [this] { return !job_.pause.load() || job_.cancel.load(); });
      speedT_ = Clock::now(); // после паузы скорость считаем заново
      speedBytes_ = done_;
      speed_ = 0.0;
    }
    return !job_.cancel.load() && !st_.stop_requested();
  }

  Progress snapshot() const {
    Progress p;
    p.state = state_;
    p.done = done_;
    p.total = total_;
    p.speed = speed_;
    p.eta = (speed_ > 1.0 && total_ > done_)
                ? static_cast<qint64>(static_cast<double>(total_ - done_) / speed_)
                : -1;
    p.current = current_;
    p.errors = errors_;
    p.firstError = firstError_;
    p.items = items_;
    p.renamed = renamed_;
    p.replaced = replaced_;
    p.skipped = skipped_;
    p.needPassword = needPassword_;
    return p;
  }

  // Отправка прогресса не чаще раза в 100 мс. Скорость — экспоненциальное сглаживание
  // по окнам не короче 0.3 с (устойчиво к скачкам при мелких файлах).
  void post(bool force = false) {
    const auto now = Clock::now();
    if (!force && now - lastPost_ < std::chrono::milliseconds(100)) {
      return;
    }
    lastPost_ = now;
    const double dt = std::chrono::duration<double>(now - speedT_).count();
    if (dt >= 0.3) {
      const double inst = static_cast<double>(done_ - speedBytes_) / dt;
      speed_ = speed_ <= 0.0 ? inst : 0.7 * speed_ + 0.3 * inst;
      speedT_ = now;
      speedBytes_ = done_;
    }
    if (avgSpeed_) { // архиваторы: средняя скорость с начала (без пауз) даёт ровное «осталось»
      const double el = std::chrono::duration<double>(now - runStart_).count() - pausedSec_;
      speed_ = el >= 3.0 ? static_cast<double>(done_) / el : 0.0;
    }
    const Progress p = snapshot();
    const int id = job_.id;
    QMetaObject::invokeMethod(q_, [q = q_, id, p] { q->apply(id, p); }, Qt::QueuedConnection);
  }

  void finish(State s) {
    state_ = s;
    if (s == State::Done) {
      done_ = total_;
    }
    const Progress p = snapshot();
    const int id = job_.id;
    QMetaObject::invokeMethod(q_, [q = q_, id, p] { q->finishJob(id, p); }, Qt::QueuedConnection);
  }

  void fail(const QString &name, const QString &msg) {
    ++errors_;
    if (firstError_.isEmpty()) {
      firstError_ = QStringLiteral("%1: %2").arg(name, msg);
    }
  }

  // ---- подготовка: размеры и количества ----

  qint64 treeSize(const QString &path) {
    struct stat sb {};
    if (::lstat(enc(path).constData(), &sb) != 0) {
      return 0;
    }
    if (!S_ISDIR(sb.st_mode)) {
      return S_ISREG(sb.st_mode) ? static_cast<qint64>(sb.st_size) : 0;
    }
    qint64 sum = 0;
    int n = 0;
    QDirIterator it(path, kAll, QDirIterator::Subdirectories);
    while (it.hasNext()) {
      it.next();
      if ((++n & 255) == 0 && !alive()) {
        return sum;
      }
      const QFileInfo fi = it.fileInfo();
      if (!fi.isDir() && !fi.isSymLink()) {
        sum += fi.size();
      }
    }
    return sum;
  }

  qint64 treeCount(const QString &path) {
    qint64 n = 1;
    struct stat sb {};
    if (::lstat(enc(path).constData(), &sb) != 0 || !S_ISDIR(sb.st_mode)) {
      return n;
    }
    QDirIterator it(path, kAll, QDirIterator::Subdirectories);
    while (it.hasNext()) {
      it.next();
      if ((++n & 255) == 0 && !alive()) {
        return n;
      }
    }
    return n;
  }

  // ---- конфликты имён ----

  // Спрашивает пользователя и ждёт ответа. Время ожидания в скорость не входит.
  Answer askUser(const QString &src, const QString &dst) {
    Conflict c;
    c.active = true;
    const QFileInfo s(src);
    const QFileInfo d(dst);
    c.name = d.fileName();
    c.srcPath = src;
    c.dstPath = dst;
    c.srcSize = s.size();
    c.dstSize = d.size();
    c.srcTime = s.lastModified();
    c.dstTime = d.lastModified();
    {
      std::lock_guard lk(job_.m);
      job_.answerReady = false;
      job_.applyAll = false;
    }
    const int id = job_.id;
    QMetaObject::invokeMethod(q_, [q = q_, id, c] { q->setConflict(id, c); }, Qt::QueuedConnection);

    std::unique_lock lk(job_.m);
    job_.cv.wait(lk, st_, [this] { return job_.answerReady || job_.cancel.load(); });
    if (!job_.answerReady) {
      return Answer::Skip; // отмена или выход: дальше alive() вернёт false
    }
    speedT_ = Clock::now();
    speedBytes_ = done_;
    speed_ = 0.0;
    if (job_.applyAll) {
      sticky_ = job_.answer;
    }
    return job_.answer;
  }

  Answer decide(const QString &src, const QString &dst) {
    if (sticky_) {
      return *sticky_; // «применить ко всем»
    }
    return askUser(src, dst);
  }

  bool keepBothAlways() const { return job_.policy == ConflictPolicy::KeepBoth || !q_->interactive_.load(); }

  // Копирует под свободным именем рядом с занятым dst: name_copy.ext.
  bool placeRenamed(const QString &src, const QString &dst, bool move) {
    const QFileInfo di(dst);
    const QString target = di.dir().filePath(mango::fileops::uniqueName(di.absolutePath(), di.fileName()));
    ++renamed_;
    return copyEntry(src, target, move);
  }

  // Кладёт src в dst с учётом того, что dst может уже существовать.
  // move: источник удаляется по мере успешного копирования (файл за файлом).
  bool place(const QString &src, const QString &dst, bool move) {
    if (!taken(dst)) {
      return copyEntry(src, dst, move);
    }
    const bool sDir = isRealDir(src);
    const bool dDir = isRealDir(dst);
    if (keepBothAlways() || sDir != dDir || sameFile(src, dst)) {
      return placeRenamed(src, dst, move);
    }
    if (sDir) {
      return copyEntry(src, dst, move); // папка в папку: слияние, конфликты решаются по файлам внутри
    }
    switch (decide(src, dst)) {
    case Answer::Skip:
      ++skipped_;
      done_ += treeSize(src);
      post();
      return true;
    case Answer::KeepBoth: return placeRenamed(src, dst, move);
    case Answer::Replace:
      ++replaced_;
      return copyEntry(src, dst, move, true);
    }
    return false;
  }

  // ---- копирование ----

  // Файл кусками по 4 MiB через copy_file_range (копирование внутри ядра, без буфера
  // в пользовательской памяти); если ядро/ФС не умеет — read/write по 1 MiB.
  // replace: пишем во временный файл рядом и подменяем переименованием, чтобы оригинал не пострадал при сбое.
  bool copyFile(const QString &src, const QString &dst, const struct stat &sb, bool replace) {
    const QString name = QFileInfo(src).fileName();
    const QString outPath = replace ? dst + QStringLiteral(".ebony-part") : dst;
    const int in = ::open(enc(src).constData(), O_RDONLY | O_CLOEXEC);
    if (in < 0) {
      fail(name, errText(errno));
      return false;
    }
    if (replace) {
      ::unlink(enc(outPath).constData()); // остаток прерванной замены
    }
    const int out = ::open(enc(outPath).constData(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, sb.st_mode & 0777);
    if (out < 0) {
      const int e = errno;
      ::close(in);
      fail(name, errText(e));
      return false;
    }
    ::posix_fadvise(in, 0, 0, POSIX_FADV_SEQUENTIAL);
    constexpr std::size_t kChunk = std::size_t{4} << 20;
    std::vector<char> buf;
    bool viaKernel = true;
    bool ok = true;
    while (true) {
      if (!alive()) {
        ok = false; // отмена: не ошибка, но частичный файл удалим
        break;
      }
      ssize_t n = 0;
      if (viaKernel) {
        n = ::copy_file_range(in, nullptr, out, nullptr, kChunk, 0);
        if (n < 0 && (errno == EXDEV || errno == ENOSYS || errno == EINVAL || errno == EOPNOTSUPP ||
                      errno == EPERM)) {
          viaKernel = false; // переключаемся на read/write с того же места
          continue;
        }
      }
      if (!viaKernel) {
        if (buf.empty()) {
          buf.resize(std::size_t{1} << 20);
        }
        n = ::read(in, buf.data(), buf.size());
        for (ssize_t off = 0; n > 0 && off < n;) {
          const ssize_t w = ::write(out, buf.data() + off, static_cast<std::size_t>(n - off));
          if (w < 0) {
            n = -1;
            break;
          }
          off += w;
        }
      }
      if (n < 0) {
        fail(name, errText(errno));
        ok = false;
        break;
      }
      if (n == 0) {
        break; // EOF
      }
      done_ += n;
      post();
    }
    if (ok) { // права и время изменения как у оригинала
      ::fchmod(out, sb.st_mode & 07777);
      const timespec ts[2] = {sb.st_atim, sb.st_mtim};
      ::futimens(out, ts);
    }
    ::close(in);
    if (::close(out) != 0 && ok) {
      fail(name, errText(errno));
      ok = false;
    }
    if (ok && replace && ::rename(enc(outPath).constData(), enc(dst).constData()) != 0) {
      fail(name, errText(errno));
      ok = false;
    }
    if (!ok) {
      ::unlink(enc(outPath).constData());
    }
    return ok;
  }

  // Рекурсивно копирует файл/папку/симлинк. true = скопировано без ошибок.
  // Если dst — уже существующая папка, содержимое сливается с ней.
  // move: после успешной копии каждого файла удаляет его источник (пустые папки тоже).
  bool copyEntry(const QString &src, const QString &dst, bool move, bool replace = false) {
    const QString name = QFileInfo(src).fileName();
    struct stat sb {};
    if (::lstat(enc(src).constData(), &sb) != 0) {
      fail(name, errText(errno));
      return false;
    }
    current_ = name;
    if (S_ISDIR(sb.st_mode)) {
      const bool existed = isRealDir(dst);
      // Временно даём себе rwx, чтобы можно было писать внутрь; итоговые права ставим в конце.
      if (!existed && ::mkdir(enc(dst).constData(), (sb.st_mode & 07777) | S_IRWXU) != 0) {
        fail(name, errText(errno));
        return false;
      }
      bool ok = true;
      const QStringList names = QDir(src).entryList(kAll, QDir::NoSort);
      for (const QString &n : names) {
        if (!alive()) {
          return false;
        }
        ok = place(src + QLatin1Char('/') + n, dst + QLatin1Char('/') + n, move) && ok;
      }
      if (ok && !existed) {
        ::chmod(enc(dst).constData(), sb.st_mode & 07777);
        const timespec ts[2] = {sb.st_atim, sb.st_mtim};
        ::utimensat(AT_FDCWD, enc(dst).constData(), ts, 0);
      }
      if (ok && move) {
        ::rmdir(enc(src).constData()); // пустая после переноса; с пропущенными файлами останется
      }
      return ok;
    }
    if (S_ISLNK(sb.st_mode)) {
      std::vector<char> buf(4096);
      const ssize_t n = ::readlink(enc(src).constData(), buf.data(), buf.size() - 1);
      if (n < 0) {
        fail(name, errText(errno));
        return false;
      }
      buf[static_cast<std::size_t>(n)] = '\0';
      if (replace) {
        ::unlink(enc(dst).constData());
      }
      if (::symlink(buf.data(), enc(dst).constData()) != 0) {
        fail(name, errText(errno));
        return false;
      }
      if (move) {
        ::unlink(enc(src).constData());
      }
      return true;
    }
    if (S_ISREG(sb.st_mode)) {
      if (!copyFile(src, dst, sb, replace)) {
        return false;
      }
      if (move && ::unlink(enc(src).constData()) != 0) {
        fail(name, errText(errno));
        return false;
      }
      return true;
    }
    fail(name, QStringLiteral("unsupported file type"));
    return false;
  }

  void doCopyMove(bool move) {
    const QString &dstDir = job_.dst;
    std::vector<qint64> sizes;
    for (const QString &s : job_.sources) {
      sizes.push_back(treeSize(s));
      total_ += sizes.back();
      if (!alive()) {
        return;
      }
    }
    state_ = State::Running;
    speedT_ = Clock::now();
    speedBytes_ = 0;
    post(true);

    const QString canonDst = QFileInfo(dstDir).canonicalFilePath();
    for (qsizetype i = 0; i < job_.sources.size(); ++i) {
      if (!alive()) {
        return;
      }
      const QString &src = job_.sources[i];
      const QString name = QFileInfo(src).fileName();
      const qint64 size = sizes[static_cast<std::size_t>(i)];
      current_ = name;
      post(true);
      if (intoSelf(src, dstDir)) {
        fail(name, QStringLiteral("cannot place a folder inside itself"));
        continue;
      }
      if (move && QFileInfo(QFileInfo(src).absolutePath()).canonicalFilePath() == canonDst) {
        done_ += size; // перенос в ту же папку ничего не меняет
        continue;
      }

      const QString dstPath = QDir(dstDir).filePath(name);
      const bool existed = taken(dstPath);
      QString target = dstPath;
      bool fresh = !existed; // цель создаём мы: при ошибке можно убрать недокопированное
      if (existed && keepBothAlways()) {
        target = QDir(dstDir).filePath(mango::fileops::uniqueName(dstDir, name));
        ++renamed_;
        fresh = true;
      }
      if (move && fresh) { // тот же раздел: мгновенный rename
        if (::rename(enc(src).constData(), enc(target).constData()) == 0) {
          done_ += size;
          ++items_;
          post();
          continue;
        }
        if (errno != EXDEV) {
          fail(name, errText(errno));
          continue;
        }
      }
      const int skippedBefore = skipped_;
      // Новая цель: копируем целиком, источник удаляем только после полностью успешной копии.
      // Существующая цель (слияние/замена): место и конфликты разбирает place().
      const bool ok = fresh ? copyEntry(src, target, false) : place(src, target, move);
      if (!ok) {
        if (fresh) {
          std::error_code ec; // убираем недокопированное, но только то, что создали сами
          std::filesystem::remove_all(std::filesystem::path(enc(target).constData()), ec);
        }
        continue;
      }
      if (fresh && move) {
        std::error_code ec;
        std::filesystem::remove_all(std::filesystem::path(enc(src).constData()), ec);
        if (ec) {
          fail(name, QString::fromStdString(ec.message()));
        }
      }
      if (skipped_ == skippedBefore) {
        ++items_;
      }
    }
  }

  // ---- удаление и ссылки ----

  void removeTree(const QString &path) {
    if (!alive()) {
      return;
    }
    const QString name = QFileInfo(path).fileName();
    struct stat sb {};
    if (::lstat(enc(path).constData(), &sb) != 0) {
      fail(name, errText(errno));
      return;
    }
    current_ = name;
    if (S_ISDIR(sb.st_mode)) {
      const QStringList names = QDir(path).entryList(kAll, QDir::NoSort);
      for (const QString &n : names) {
        removeTree(path + QLatin1Char('/') + n);
      }
      if (!alive()) {
        return;
      }
      if (::rmdir(enc(path).constData()) != 0) {
        fail(name, errText(errno));
      }
    } else if (::unlink(enc(path).constData()) != 0) {
      fail(name, errText(errno));
    }
    ++done_;
    post();
  }

  void doDelete() {
    for (const QString &s : job_.sources) {
      total_ += treeCount(s);
      if (!alive()) {
        return;
      }
    }
    state_ = State::Running;
    post(true);
    for (const QString &s : job_.sources) {
      if (!alive()) {
        return;
      }
      removeTree(s);
      ++items_;
    }
  }

  void doSymlink() {
    total_ = job_.sources.size();
    state_ = State::Running;
    post(true);
    for (const QString &s : job_.sources) {
      if (!alive()) {
        return;
      }
      const QFileInfo fi(s);
      current_ = fi.fileName();
      const QString unique = mango::fileops::uniqueName(job_.dst, fi.fileName());
      if (unique != fi.fileName()) {
        ++renamed_;
      }
      const QString target = QDir(job_.dst).filePath(unique);
      if (::symlink(enc(fi.absoluteFilePath()).constData(), enc(target).constData()) != 0) {
        fail(fi.fileName(), errText(errno));
      } else {
        ++items_;
      }
      ++done_;
      post();
    }
  }

  OperationQueue *q_;
  Job &job_;
  std::stop_token st_;
  State state_ = State::Scanning;
  qint64 total_ = 0;
  qint64 done_ = 0;
  int errors_ = 0;
  QString firstError_;
  QString current_;
  int items_ = 0;
  int renamed_ = 0;
  int replaced_ = 0;
  int skipped_ = 0;
  std::optional<Answer> sticky_; // ответ, выбранный с «применить ко всем»
  double speed_ = 0.0;
  Clock::time_point lastPost_{};
  Clock::time_point speedT_ = Clock::now();
  qint64 speedBytes_ = 0;
  bool avgSpeed_ = false;
  bool needPassword_ = false;
  Clock::time_point runStart_ = Clock::now();
  double pausedSec_ = 0.0;
};

// ---------- OperationQueue ----------

OperationQueue::OperationQueue(QObject *parent) : QObject(parent) {
  thread_ = std::jthread([this](std::stop_token st) { threadMain(st); });
}

OperationQueue::~OperationQueue() = default; // thread_ останавливается и join-ится сам

void OperationQueue::threadMain(std::stop_token st) {
  while (true) {
    std::shared_ptr<Job> job;
    {
      std::unique_lock lk(mu_);
      if (!cv_.wait(lk, st, [this] { return !pending_.empty(); })) {
        return; // запрошена остановка
      }
      job = pending_.front();
      pending_.pop_front();
    }
    Runner(this, *job, st).run();
  }
}

int OperationQueue::enqueue(Kind kind, const QStringList &sources, const QString &dstDir, ConflictPolicy policy) {
  auto job = std::make_shared<Job>();
  job->id = nextId_++;
  job->kind = kind;
  job->policy = policy;
  job->sources = sources;
  job->dst = dstDir;

  JobInfo info;
  info.id = job->id;
  info.kind = kind;
  info.policy = policy;
  info.title = makeTitle(kind, sources, dstDir);
  info.dstName = dstDir.isEmpty() ? QString() : folderName(dstDir);
  infos_.push_back(info);
  jobs_.insert(job->id, job);
  {
    std::lock_guard lk(mu_);
    pending_.push_back(job);
  }
  cv_.notify_one();
  emit changed();
  return job->id;
}

int OperationQueue::enqueueCommand(const Command &cmd) {
  auto job = std::make_shared<Job>();
  job->id = nextId_++;
  job->kind = Kind::Archive;
  job->policy = ConflictPolicy::KeepBoth;
  job->cmd = cmd;

  JobInfo info;
  info.id = job->id;
  info.kind = Kind::Archive;
  info.policy = ConflictPolicy::KeepBoth;
  info.title = cmd.title;
  info.okText = cmd.okText;
  info.failText = cmd.failText;
  info.silent = cmd.silent;
  infos_.push_back(info);
  jobs_.insert(job->id, job);
  {
    std::lock_guard lk(mu_);
    pending_.push_back(job);
  }
  cv_.notify_one();
  emit changed();
  return job->id;
}

OperationQueue::JobInfo *OperationQueue::find(int id) {
  for (JobInfo &i : infos_) {
    if (i.id == id) {
      return &i;
    }
  }
  return nullptr;
}

bool OperationQueue::hasActive() const {
  return std::any_of(infos_.begin(), infos_.end(), [](const JobInfo &i) { return !i.finished(); });
}

void OperationQueue::pause(int id) {
  JobInfo *i = find(id);
  const auto it = jobs_.find(id);
  if (i == nullptr || it == jobs_.end() || i->finished()) {
    return;
  }
  (*it)->pause = true;
  i->state = State::Paused;
  i->speed = 0.0;
  i->etaSec = -1;
  emit changed();
}

void OperationQueue::resume(int id) {
  JobInfo *i = find(id);
  const auto it = jobs_.find(id);
  if (i == nullptr || it == jobs_.end() || i->state != State::Paused) {
    return;
  }
  const std::shared_ptr<Job> job = *it;
  job->pause = false;
  { std::lock_guard lk(job->m); } // барьер: поток либо уже ждёт, либо увидит pause=false
  job->cv.notify_all();
  i->state = (i->total > 0 || i->done > 0) ? State::Running : State::Queued;
  emit changed();
}

void OperationQueue::cancel(int id) {
  JobInfo *i = find(id);
  const auto it = jobs_.find(id);
  if (i == nullptr || it == jobs_.end() || i->finished()) {
    return;
  }
  const std::shared_ptr<Job> job = *it;
  job->cancel = true;
  job->pause = false;
  { std::lock_guard lk(job->m); }
  job->cv.notify_all(); // будит и ожидание паузы, и ожидание ответа на вопрос

  bool waiting = false; // ещё не взята в работу: отменяем сразу
  {
    std::lock_guard lk(mu_);
    const auto p = std::find(pending_.begin(), pending_.end(), job);
    if (p != pending_.end()) {
      pending_.erase(p);
      waiting = true;
    }
  }
  if (waiting) {
    Progress pr;
    pr.state = State::Cancelled;
    finishJob(id, pr);
  } else {
    i->current = QStringLiteral("Cancelling…");
    i->conflict = Conflict{};
    emit changed();
  }
}

void OperationQueue::dismiss(int id) {
  for (qsizetype k = 0; k < infos_.size(); ++k) {
    if (infos_[k].id == id && infos_[k].finished()) {
      infos_.removeAt(k);
      jobs_.remove(id);
      emit changed();
      return;
    }
  }
}

void OperationQueue::setConflict(int id, const Conflict &c) {
  JobInfo *i = find(id);
  if (i == nullptr || i->finished()) {
    return;
  }
  i->conflict = c;
  emit changed();
}

void OperationQueue::resolveConflict(int id, Answer answer, bool applyToAll) {
  JobInfo *i = find(id);
  const auto it = jobs_.find(id);
  if (i == nullptr || it == jobs_.end() || !i->conflict.active) {
    return;
  }
  const std::shared_ptr<Job> job = *it;
  {
    std::lock_guard lk(job->m);
    job->answer = answer;
    job->applyAll = applyToAll;
    job->answerReady = true;
  }
  job->cv.notify_all();
  i->conflict = Conflict{};
  emit changed();
}

void OperationQueue::apply(int id, const Progress &p) {
  JobInfo *i = find(id);
  if (i == nullptr || i->finished()) {
    return;
  }
  if (i->state != State::Paused) { // пауза выставляется из GUI и важнее запоздавшего прогресса
    i->state = p.state;
  }
  i->done = p.done;
  i->total = p.total;
  i->speed = i->state == State::Paused ? 0.0 : p.speed;
  i->etaSec = i->state == State::Paused ? -1 : p.eta;
  i->current = p.current;
  i->errors = p.errors;
  i->firstError = p.firstError;
  i->itemsDone = p.items;
  i->renamed = p.renamed;
  i->replaced = p.replaced;
  i->skipped = p.skipped;
  emit changed();
}

void OperationQueue::finishJob(int id, const Progress &p) {
  JobInfo *i = find(id);
  if (i == nullptr) {
    return;
  }
  i->state = p.state;
  if (p.total > 0 || p.done > 0) {
    i->done = p.done;
    i->total = p.total;
  }
  i->errors = p.errors;
  i->firstError = p.firstError;
  i->itemsDone = p.items;
  i->renamed = p.renamed;
  i->replaced = p.replaced;
  i->skipped = p.skipped;
  i->passwordNeeded = p.needPassword;
  i->speed = 0.0;
  i->etaSec = -1;
  i->current.clear();
  i->conflict = Conflict{};
  std::function<void(bool, bool)> callback; // обратный вызов задачи-архиватора (в GUI-потоке)
  if (const auto jt = jobs_.constFind(id); jt != jobs_.constEnd()) {
    callback = (*jt)->cmd.finish;
  }
  jobs_.remove(id); // управляющий объект больше не нужен (поток держит свою копию)
  const JobInfo copy = *i;
  emit changed();
  emit jobFinished(copy, summaryFor(copy));
  if (callback) {
    callback(copy.state == State::Done, copy.passwordNeeded);
  }
}

// Итог для сообщения: "Copied 3 items to Documents · 1 renamed".
QString OperationQueue::summaryFor(const JobInfo &i) {
  if (i.kind == Kind::Archive) {
    switch (i.state) {
    case State::Done: return i.okText;
    case State::Failed:
      return i.failText + (i.firstError.isEmpty() ? QString() : QStringLiteral(": ") + i.firstError);
    case State::Cancelled: return QStringLiteral("Cancelled: ") + i.title;
    default: return {};
    }
  }
  switch (i.state) {
  case State::Done: {
    QString s = QStringLiteral("%1 %2").arg(pastVerb(i.kind), itemsText(i.itemsDone));
    if ((i.kind == Kind::Copy || i.kind == Kind::Move || i.kind == Kind::Symlink) && !i.dstName.isEmpty()) {
      s += QStringLiteral(" to ") + i.dstName;
    }
    if (i.renamed > 0) {
      s += QStringLiteral(" · %1 renamed").arg(i.renamed);
    }
    if (i.replaced > 0) {
      s += QStringLiteral(" · %1 replaced").arg(i.replaced);
    }
    if (i.skipped > 0) {
      s += QStringLiteral(" · %1 skipped").arg(i.skipped);
    }
    return s;
  }
  case State::Failed:
    return QStringLiteral("%1 failed: %2 error(s) (%3)").arg(verb(i.kind)).arg(i.errors).arg(i.firstError);
  case State::Cancelled: return QStringLiteral("%1 cancelled").arg(verb(i.kind));
  default: return {};
  }
}