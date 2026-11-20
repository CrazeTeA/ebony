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
  }
  return {};
}

QString pastVerb(Kind k) {
  switch (k) {
  case Kind::Copy: return QStringLiteral("Copied");
  case Kind::Move: return QStringLiteral("Moved");
  case Kind::Delete: return QStringLiteral("Deleted");
  case Kind::Symlink: return QStringLiteral("Linked");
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
  i->speed = 0.0;
  i->etaSec = -1;
  i->current.clear();
  i->conflict = Conflict{};
  jobs_.remove(id); // управляющий объект больше не нужен (поток держит свою копию)
  const JobInfo copy = *i;
  emit changed();
  emit jobFinished(copy, summaryFor(copy));
}

// Итог для сообщения: "Copied 3 items to Documents · 1 renamed".
QString OperationQueue::summaryFor(const JobInfo &i) {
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