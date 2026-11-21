#include "SearchEngine.hpp"
#include <QByteArray>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QStringList>
#include <algorithm>
#include <climits>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <dirent.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <unistd.h>
#include <unordered_map>

namespace mango::search {
namespace {
using Clock = std::chrono::steady_clock;
constexpr std::uint32_t kNoParent = 0xFFFFFFFFu;
constexpr std::size_t kFlushEntries = 32768;

// Layout of struct linux_dirent64: ino(8) off(8) reclen(2) type(1) name...
constexpr std::size_t kRecLenOff = 16;
constexpr std::size_t kTypeOff = 18;
constexpr std::size_t kNameOff = 19;

inline bool isSep(char c) {
  return c == ' ' || c == '_' || c == '-' || c == '.' || c == '/' || c == '(' || c == ')' || c == '[' || c == ']';
}

// A word boundary: start of the name, after a separator, or a lower->UPPER camelCase transition.
inline bool isBoundary(std::string_view s, std::size_t p) {
  if (p == 0 || p >= s.size()) {
    return p == 0;
  }
  const char prev = s[p - 1];
  const char cur = s[p];
  return isSep(prev) || (prev >= 'a' && prev <= 'z' && cur >= 'A' && cur <= 'Z');
}

// File system types that must not be crawled when found below the root.
bool skipFsType(std::string_view t) {
  static constexpr std::string_view kExact[] = {
      "nfs",     "nfs4",    "cifs",    "smb3",      "smbfs",   "9p",       "afs",      "ceph",    "glusterfs",
      "davfs",   "sshfs",   "fusectl", "proc",      "sysfs",   "devtmpfs", "devpts",   "cgroup",  "cgroup2",
      "pstore",  "bpf",     "tracefs", "debugfs",   "securityfs", "configfs", "autofs"};
  if (t.starts_with("fuse.")) {
    return true; // rclone, sshfs, gvfsd-fuse, portal... ("fuseblk" = local NTFS/exFAT drives, those stay)
  }
  for (const std::string_view e : kExact) {
    if (t == e) {
      return true;
    }
  }
  return false;
}

// /proc/self/mountinfo escapes special characters as octal (\040 = space).
std::string unescapeMount(std::string_view s) {
  std::string out;
  for (std::size_t i = 0; i < s.size(); ++i) {
    if (s[i] == '\\' && i + 3 < s.size() && s[i + 1] >= '0' && s[i + 1] <= '7' && s[i + 2] >= '0' &&
        s[i + 2] <= '7' && s[i + 3] >= '0' && s[i + 3] <= '7') {
      out += static_cast<char>(((s[i + 1] - '0') << 6) | ((s[i + 2] - '0') << 3) | (s[i + 3] - '0'));
      i += 3;
    } else {
      out += s[i];
    }
  }
  return out;
}

// Mount points below `root` whose file system is remote, virtual or FUSE-based (slow or unsafe to crawl).
std::vector<std::string> remoteMountPoints(const std::string &root) {
  std::vector<std::string> out;
  std::FILE *f = std::fopen("/proc/self/mountinfo", "r");
  if (f == nullptr) {
    return out;
  }
  const std::string prefix = (root == "/" ? std::string() : root) + "/";
  char *line = nullptr;
  std::size_t cap = 0;
  while (::getline(&line, &cap, f) > 0) {
    // id parent maj:min root MOUNTPOINT options [optional...] - FSTYPE source superopts
    const std::string_view l(line);
    const std::size_t dash = l.find(" - ");
    if (dash == std::string_view::npos) {
      continue;
    }
    std::size_t pos = 0;
    for (int field = 0; field < 4 && pos != std::string_view::npos; ++field) {
      pos = l.find(' ', pos);
      if (pos != std::string_view::npos) {
        ++pos;
      }
    }
    if (pos == std::string_view::npos || pos >= dash) {
      continue;
    }
    const std::size_t end = l.find(' ', pos);
    if (end == std::string_view::npos) {
      continue;
    }
    const std::string mp = unescapeMount(l.substr(pos, end - pos));
    std::string_view fs = l.substr(dash + 3);
    fs = fs.substr(0, fs.find_first_of(" \n"));
    if (mp.starts_with(prefix) && skipFsType(fs)) {
      out.push_back(mp);
    }
  }
  std::free(line);
  std::fclose(f);
  return out;
}

struct Token {
  std::string s;
  bool ascii = true;
  bool ext = false; // ".pdf": match by file extension
};

struct Pattern {
  std::vector<Token> tokens;
  bool caseSensitive = false; // smart case: any uppercase letter in the query switches it on
  bool dotQuery = false;      // the query itself starts a word with a dot: hidden folders are not penalized

  explicit Pattern(const QString &query) {
    const QStringList parts = query.split(QLatin1Char(' '), Qt::SkipEmptyParts);
    for (const QString &p : parts) {
      if (p.toLower() != p) {
        caseSensitive = true;
      }
    }
    for (const QString &p : parts) {
      const QByteArray b = (caseSensitive ? p : p.toLower()).toUtf8();
      Token t;
      t.s.assign(b.constData(), static_cast<std::size_t>(b.size()));
      for (const char ch : t.s) {
        if (static_cast<unsigned char>(ch) >= 0x80) {
          t.ascii = false;
        }
      }
      t.ext = t.s.size() > 1 && t.s[0] == '.';
      if (!t.s.empty() && t.s[0] == '.') {
        dotQuery = true;
      }
      tokens.push_back(std::move(t));
    }
  }
  bool empty() const { return tokens.empty(); }
};

// Score of one token against one name; -1 = no match. Tiers: exact > prefix > word boundary > substring > fuzzy.
int matchToken(std::string_view hay, std::string_view orig, const Token &t) {
  const std::string_view pat = t.s;
  const std::size_t n = hay.size();
  const std::size_t m = pat.size();
  if (m > n) {
    return -1;
  }
  if (t.ext) { // ".pdf": names ending with it (a plain prefix, e.g. ".gitignore" for ".git", ranks lower)
    const int len = static_cast<int>(std::min<std::size_t>(n - m, 60));
    if (hay.ends_with(pat)) {
      return 6000 - len;
    }
    return hay.starts_with(pat) ? 5000 - len : -1;
  }
  if (n == m && hay == pat) {
    return 10000;
  }
  const std::size_t first = hay.find(pat);
  if (first != std::string_view::npos) {
    int best = -1;
    std::size_t bestPos = first;
    std::size_t p = first;
    for (int tries = 0; p != std::string_view::npos && tries < 8; ++tries) {
      const int s = p == 0 ? 5000 : (isBoundary(orig, p) ? 2500 : 1500);
      if (s > best) {
        best = s;
        bestPos = p;
      }
      if (s >= 2500) {
        break;
      }
      p = hay.find(pat, p + 1);
    }
    return best - static_cast<int>(std::min<std::size_t>(n - m, 60)) -
           static_cast<int>(std::min<std::size_t>(bestPos, 40));
  }
  if (!t.ascii) {
    return -1; // fuzzy matching only for ASCII patterns (bytes of multi-byte characters must not mix)
  }
  // Fuzzy: all pattern characters in order. Forward pass finds the end, backward pass tightens the start.
  std::size_t pi = 0;
  std::size_t last = 0;
  for (std::size_t i = 0; i < n && pi < m; ++i) {
    if (hay[i] == pat[pi]) {
      last = i;
      ++pi;
    }
  }
  if (pi < m) {
    return -1;
  }
  std::size_t pj = m;
  std::size_t i = last + 1;
  while (pj > 0) {
    --i;
    if (hay[i] == pat[pj - 1]) {
      --pj;
    }
  }
  int score = 0;
  int run = 0;
  std::size_t prev = std::string_view::npos;
  pi = 0;
  for (std::size_t k = i; k <= last && pi < m; ++k) {
    if (hay[k] != pat[pi]) {
      continue;
    }
    score += 16;
    if (isBoundary(orig, k)) {
      score += k == 0 ? 24 : 20;
    }
    if (prev != std::string_view::npos) {
      if (k == prev + 1) {
        ++run;
        score += 16 + std::min(run, 4) * 4; // consecutive characters
      } else {
        run = 0;
        score -= 3 + static_cast<int>(std::min<std::size_t>(k - prev - 1, 20)); // gap
      }
    }
    prev = k;
    ++pi;
  }
  score = 300 + score - static_cast<int>(std::min<std::size_t>(n - m, 40));
  return std::clamp(score, 1, 1400);
}

int scoreEntry(const Chunk &c, std::size_t i, const Pattern &p) {
  const std::string_view hay = p.caseSensitive ? c.name(i) : c.lowerName(i);
  // camelCase needs the original letters; only valid when folding did not change the length (ASCII).
  const std::string_view orig = (c.flags[i] & Chunk::kAscii) ? c.name(i) : hay;
  int total = 0;
  for (const Token &t : p.tokens) {
    const int s = matchToken(hay, orig, t);
    if (s < 0) {
      return -1;
    }
    total += s;
  }
  if ((c.flags[i] & Chunk::kInHidden) != 0 && !p.dotQuery) {
    total -= 400; // matches inside hidden folders rank lower, unless the query itself starts with a dot
  }
  total -= std::min<int>(c.depth[i], 20) * 8; // shallower is better
  return std::max(total, 0);
}

struct Item {
  int score;
  const Chunk *chunk;
  std::uint32_t idx;
};

// The best K items (min-heap on the score).
class TopK {
public:
  explicit TopK(std::size_t k) : k_(std::max<std::size_t>(k, 1)) {}
  bool wants(int score) const { return heap_.size() < k_ || score > heap_.front().score; }
  void push(const Item &it) {
    if (heap_.size() < k_) {
      heap_.push_back(it);
      std::push_heap(heap_.begin(), heap_.end(), cmp);
    } else if (it.score > heap_.front().score) {
      std::pop_heap(heap_.begin(), heap_.end(), cmp);
      heap_.back() = it;
      std::push_heap(heap_.begin(), heap_.end(), cmp);
    }
  }
  void merge(const TopK &o) {
    for (const Item &it : o.heap_) {
      push(it);
    }
  }
  std::vector<Item> sorted() const {
    std::vector<Item> v = heap_;
    std::sort(v.begin(), v.end(), [](const Item &a, const Item &b) {
      if (a.score != b.score) {
        return a.score > b.score;
      }
      return a.chunk->lowerName(a.idx) < b.chunk->lowerName(b.idx);
    });
    return v;
  }

private:
  static bool cmp(const Item &a, const Item &b) { return a.score > b.score; }
  std::size_t k_;
  std::vector<Item> heap_;
};

void scanChunk(const Chunk &c, const Pattern &p, TopK &top, std::uint64_t &matches) {
  const std::size_t n = c.size();
  for (std::size_t i = 0; i < n; ++i) {
    const int s = scoreEntry(c, i, p);
    if (s < 0) {
      continue;
    }
    ++matches;
    if (top.wants(s)) {
      top.push({s, &c, static_cast<std::uint32_t>(i)});
    }
  }
}
} // namespace

// ---------- ChunkBuilder: per-thread accumulation, then publish ----------

class ChunkBuilder {
public:
  ChunkBuilder() { reset(); }
  std::size_t size() const { return c_->size(); }

  void add(const char *name, std::size_t len, std::uint32_t dirId, std::uint8_t flags, std::uint8_t depth) {
    bool ascii = true;
    for (std::size_t i = 0; i < len; ++i) {
      if (static_cast<unsigned char>(name[i]) >= 0x80) {
        ascii = false;
        break;
      }
    }
    c_->names.insert(c_->names.end(), name, name + len);
    c_->nameOff.push_back(static_cast<std::uint32_t>(c_->names.size()));
    if (ascii) {
      for (std::size_t i = 0; i < len; ++i) {
        char ch = name[i];
        if (ch >= 'A' && ch <= 'Z') {
          ch = static_cast<char>(ch + 32);
        }
        c_->lower.push_back(ch);
      }
    } else {
      const QByteArray lw = QString::fromUtf8(name, static_cast<qsizetype>(len)).toLower().toUtf8();
      c_->lower.insert(c_->lower.end(), lw.constData(), lw.constData() + lw.size());
    }
    c_->lowerOff.push_back(static_cast<std::uint32_t>(c_->lower.size()));
    c_->dirId.push_back(dirId);
    c_->flags.push_back(static_cast<std::uint8_t>(flags | (ascii ? Chunk::kAscii : 0)));
    c_->depth.push_back(depth);
  }

  void flush(Index &idx) {
    if (c_->size() == 0) {
      return;
    }
    if (c_->size() < kFlushEntries / 2) { // early small chunks: give the unused capacity back
      c_->names.shrink_to_fit();
      c_->lower.shrink_to_fit();
      c_->nameOff.shrink_to_fit();
      c_->lowerOff.shrink_to_fit();
      c_->dirId.shrink_to_fit();
      c_->flags.shrink_to_fit();
      c_->depth.shrink_to_fit();
    }
    idx.publish(std::move(c_));
    reset();
  }

private:
  void reset() {
    constexpr std::size_t kInit = 2048;
    c_ = std::make_shared<Chunk>();
    c_->names.reserve(kInit * 20);
    c_->lower.reserve(kInit * 20);
    c_->nameOff.reserve(kInit + 1);
    c_->lowerOff.reserve(kInit + 1);
    c_->dirId.reserve(kInit);
    c_->flags.reserve(kInit);
    c_->depth.reserve(kInit);
  }
  std::shared_ptr<Chunk> c_;
};

// ---------- Index ----------

Index::Index(const QString &root, Options opts) : root_(QDir::cleanPath(root)), opts_(std::move(opts)) {
  // The crawl runs on the canonical path so that it matches the paths in /proc/self/mountinfo.
  const QString canon = QFileInfo(root_).canonicalFilePath();
  crawlRoot_ = canon.isEmpty() ? root_ : canon;
  const QByteArray b = QFile::encodeName(crawlRoot_);
  dirs_.push_back({kNoParent, std::string(b.constData(), static_cast<std::size_t>(b.size()))});
}

Index::~Index() { stop(); }

void Index::start() {
  if (started_) {
    return;
  }
  started_ = true;
  int n = opts_.threads;
  if (n <= 0) {
    n = std::clamp(static_cast<int>(std::thread::hardware_concurrency()), 2, 12);
  }
  if (opts_.skipRemoteMounts) {
    for (std::string &mp : remoteMountPoints(dirs_[0].name)) {
      opts_.skipPaths.push_back(std::move(mp));
    }
  }
  queue_.push_back({dirs_[0].name, 0, 0, false});
  alive_ = n;
  for (int i = 0; i < n; ++i) {
    threads_.emplace_back([this] { worker(); });
  }
}

void Index::stop() {
  stop_ = true;
  qcv_.notify_all();
  for (std::thread &t : threads_) {
    if (t.joinable()) {
      t.join();
    }
  }
  threads_.clear();
  if (!done_.load()) {
    markDone();
  }
}

void Index::markDone() {
  {
    std::lock_guard lk(mu_);
    done_ = true;
  }
  cv_.notify_all();
}

void Index::publish(std::shared_ptr<const Chunk> c) {
  const std::size_t n = c->size();
  {
    std::lock_guard lk(mu_);
    chunks_.push_back(std::move(c));
  }
  if (count_.fetch_add(n) + n > opts_.maxEntries) {
    limit_ = true;
    qcv_.notify_all();
  }
  cv_.notify_all();
}

bool Index::collect(std::size_t from, std::vector<std::shared_ptr<const Chunk>> &out) const {
  std::lock_guard lk(mu_);
  for (std::size_t i = from; i < chunks_.size(); ++i) {
    out.push_back(chunks_[i]);
  }
  return done_.load() && from + out.size() >= chunks_.size();
}

void Index::waitForMore(std::size_t have, std::chrono::milliseconds timeout) const {
  std::unique_lock lk(mu_);
  cv_.wait_for(lk, timeout, [&] { return chunks_.size() > have || done_.load(); });
}

std::uint32_t Index::registerDir(std::uint32_t parent, std::string name) {
  std::lock_guard lk(dirsMu_);
  dirs_.push_back({parent, std::move(name)});
  return static_cast<std::uint32_t>(dirs_.size() - 1);
}

QString Index::dirPath(std::uint32_t id) const {
  std::string out;
  {
    std::lock_guard lk(dirsMu_);
    std::vector<std::uint32_t> chain;
    for (std::uint32_t cur = id; cur != kNoParent; cur = dirs_[cur].parent) {
      chain.push_back(cur);
    }
    for (auto it = chain.rbegin(); it != chain.rend(); ++it) {
      const std::string &n = dirs_[*it].name;
      if (it == chain.rbegin()) {
        out = n; // the root keeps its absolute path
      } else {
        if (out.empty() || out.back() != '/') {
          out += '/';
        }
        out += n;
      }
    }
  }
  QString p = QFile::decodeName(QByteArray(out.data(), static_cast<qsizetype>(out.size())));
  if (crawlRoot_ != root_) { // show paths under the root the caller asked for, not the canonical one
    if (p == crawlRoot_) {
      p = root_;
    } else if (p.startsWith(crawlRoot_ + QLatin1Char('/'))) {
      p = root_ + p.mid(crawlRoot_.size());
    }
  }
  return p;
}

bool Index::skipDir(const std::string &childPath, const char *name, std::size_t len) const {
  for (const std::string &s : opts_.skipNames) {
    if (s.size() == len && std::memcmp(s.data(), name, len) == 0) {
      return true;
    }
  }
  for (const std::string &p : opts_.skipPaths) {
    if (p == childPath) {
      return true;
    }
  }
  return false;
}

void Index::scanDir(const Work &w, std::vector<char> &buf, ChunkBuilder &cb, std::vector<Work> &found) {
  const int fd = ::open(w.path.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
  if (fd < 0) {
    return; // no access or the folder vanished: skip silently
  }
  const std::uint8_t childDepth = static_cast<std::uint8_t>(std::min<int>(w.depth + 1, 255));
  for (;;) {
    const long n = ::syscall(SYS_getdents64, fd, buf.data(), buf.size());
    if (n <= 0) {
      break;
    }
    for (long off = 0; off < n;) {
      const char *rec = buf.data() + off;
      std::uint16_t reclen = 0;
      std::memcpy(&reclen, rec + kRecLenOff, sizeof reclen);
      off += reclen;
      const char *nm = rec + kNameOff;
      if (nm[0] == '.' && (nm[1] == '\0' || (nm[1] == '.' && nm[2] == '\0'))) {
        continue;
      }
      if (!opts_.includeHidden && nm[0] == '.') {
        continue;
      }
      unsigned char type = static_cast<unsigned char>(rec[kTypeOff]);
      if (type == DT_UNKNOWN) { // some file systems do not fill d_type
        struct stat st {};
        if (::fstatat(fd, nm, &st, AT_SYMLINK_NOFOLLOW) == 0) {
          type = S_ISDIR(st.st_mode) ? DT_DIR : (S_ISLNK(st.st_mode) ? DT_LNK : DT_REG);
        }
      }
      const std::size_t len = std::strlen(nm);
      const bool isDir = type == DT_DIR;
      const bool hiddenEntry = w.hidden || nm[0] == '.';
      std::uint8_t flags = 0;
      if (isDir) {
        flags |= Chunk::kDir;
      } else if (type == DT_LNK) {
        flags |= Chunk::kSymlink;
      }
      if (hiddenEntry) {
        flags |= Chunk::kInHidden;
      }
      cb.add(nm, len, w.dirId, flags, w.depth);
      if (isDir) {
        std::string child = w.path;
        if (child.empty() || child.back() != '/') {
          child += '/';
        }
        child.append(nm, len);
        if (!skipDir(child, nm, len)) {
          const std::uint32_t id = registerDir(w.dirId, std::string(nm, len));
          found.push_back({std::move(child), id, childDepth, hiddenEntry});
        }
      }
      if (cb.size() >= kFlushEntries) {
        cb.flush(*this);
      }
    }
  }
  ::close(fd);
}

void Index::worker() {
  std::vector<char> buf(std::size_t{1} << 18);
  ChunkBuilder cb;
  std::vector<Work> found;
  auto lastFlush = Clock::now();
  for (;;) {
    Work w;
    {
      std::unique_lock lk(qmu_);
      qcv_.wait(lk, [this] { return stop_.load() || limit_.load() || !queue_.empty() || active_ == 0; });
      if (stop_.load() || limit_.load() || queue_.empty()) {
        break; // finished (queue empty and nobody is working), or stopped
      }
      w = std::move(queue_.front()); // FIFO: shallow directories first, so useful results come early
      queue_.pop_front();
      ++active_;
    }
    found.clear();
    scanDir(w, buf, cb, found);
    const auto now = Clock::now();
    if (cb.size() > 0 && now - lastFlush >= std::chrono::milliseconds(40)) {
      cb.flush(*this); // publish early so that the first results appear quickly
      lastFlush = now;
    }
    bool wake = false;
    {
      std::lock_guard lk(qmu_);
      wake = !found.empty();
      for (Work &f : found) {
        queue_.push_back(std::move(f));
      }
      --active_;
      wake = wake || active_ == 0;
    }
    if (wake) {
      qcv_.notify_all();
    }
  }
  cb.flush(*this);
  if (--alive_ == 0) {
    markDone();
  }
}

// ---------- Search ----------

Search::Search(std::shared_ptr<Index> index, const QString &query, std::size_t topK, Callback cb)
    : index_(std::move(index)), query_(query), topK_(topK), cb_(std::move(cb)) {
  thread_ = std::jthread([this](std::stop_token st) { run(st); });
}

Search::~Search() { cancel(); }

void Search::cancel() { thread_.request_stop(); }

void Search::run(std::stop_token st) {
  const auto t0 = Clock::now();
  const Pattern pat(query_);
  TopK top(topK_);
  std::uint64_t scanned = 0;
  std::uint64_t matches = 0;

  const auto report = [&](bool isFinal) {
    Snapshot s;
    s.scanned = scanned;
    s.matches = matches;
    s.ms = std::chrono::duration<double, std::milli>(Clock::now() - t0).count();
    s.crawlDone = index_->done();
    s.final = isFinal;
    QString base = index_->root();
    if (!base.endsWith(QLatin1Char('/'))) {
      base += QLatin1Char('/');
    }
    std::unordered_map<std::uint32_t, QString> dirCache;
    for (const Item &it : top.sorted()) {
      const Chunk &c = *it.chunk;
      const std::uint32_t did = c.dirId[it.idx];
      auto f = dirCache.find(did);
      if (f == dirCache.end()) {
        f = dirCache.emplace(did, index_->dirPath(did)).first;
      }
      const std::string_view nm = c.name(it.idx);
      Result r;
      r.name = QFile::decodeName(QByteArray(nm.data(), static_cast<qsizetype>(nm.size())));
      const QString &dir = f->second;
      if (dir.endsWith(QLatin1Char('/'))) {
        r.path = dir + r.name;
      } else {
        r.path = dir + QLatin1Char('/') + r.name;
      }
      r.dir = dir.startsWith(base) ? dir.mid(base.size()) : QString();
      r.isDir = (c.flags[it.idx] & Chunk::kDir) != 0;
      r.score = it.score;
      s.top.push_back(std::move(r));
    }
    cb_(s);
  };

  if (pat.empty()) {
    report(true);
    return;
  }
  const std::size_t hw = std::max<std::size_t>(1, std::thread::hardware_concurrency());
  std::size_t next = 0;
  auto lastEmit = t0 - std::chrono::seconds(1);
  std::vector<std::shared_ptr<const Chunk>> batch;
  for (;;) {
    if (st.stop_requested()) {
      return;
    }
    batch.clear();
    const bool finished = index_->collect(next, batch);
    if (!batch.empty()) {
      for (const auto &c : batch) {
        scanned += c->size();
      }
      const std::size_t workers = batch.size() >= 4 ? std::min<std::size_t>({hw, batch.size(), 8}) : 1;
      if (workers <= 1) {
        for (const auto &c : batch) {
          scanChunk(*c, pat, top, matches);
        }
      } else {
        std::atomic<std::size_t> nextIdx{0};
        std::vector<TopK> locals(workers, TopK(topK_));
        std::vector<std::uint64_t> counts(workers, 0);
        const auto work = [&](std::size_t w) {
          for (std::size_t i = nextIdx++; i < batch.size() && !st.stop_requested(); i = nextIdx++) {
            scanChunk(*batch[i], pat, locals[w], counts[w]);
          }
        };
        std::vector<std::thread> pool;
        for (std::size_t w = 1; w < workers; ++w) {
          pool.emplace_back(work, w);
        }
        work(0); // the calling thread takes part too
        for (std::thread &t : pool) {
          t.join();
        }
        for (std::size_t w = 0; w < workers; ++w) {
          top.merge(locals[w]);
          matches += counts[w];
        }
      }
      next += batch.size();
    }
    const auto now = Clock::now();
    if (finished || (!batch.empty() && now - lastEmit >= std::chrono::milliseconds(33))) {
      report(finished);
      lastEmit = now;
    }
    if (finished) {
      return;
    }
    if (batch.empty()) {
      index_->waitForMore(next, std::chrono::milliseconds(20));
    }
  }
}
} // namespace mango::search