#pragma once
#include <QString>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

// Fast in-memory file name search. Index = parallel crawl of a folder tree (getdents64, no stat per file);
// Search = ranked matching over the published chunks, streaming partial results while the crawl is running.
namespace mango::search {

struct Options {
  bool includeHidden = true;
  bool skipRemoteMounts = true; // do not descend into network / FUSE / pseudo file systems below the root
  std::vector<std::string> skipNames{".git", "node_modules", ".cache", "__pycache__"};
  std::vector<std::string> skipPaths{"/proc", "/sys", "/dev", "/run"};
  std::size_t maxEntries = 3'000'000;
  int threads = 0; // 0 = automatic
};

// An immutable block of entries (structure of arrays). Published once, never modified afterwards.
struct Chunk {
  enum : std::uint8_t { kDir = 1, kSymlink = 2, kAscii = 4, kInHidden = 8 };
  std::vector<char> names; // original names, back to back
  std::vector<char> lower; // case-folded names (used for case-insensitive matching)
  std::vector<std::uint32_t> nameOff{0};
  std::vector<std::uint32_t> lowerOff{0};
  std::vector<std::uint32_t> dirId; // containing directory (see Index::dirPath)
  std::vector<std::uint8_t> flags;
  std::vector<std::uint8_t> depth; // depth of the containing directory below the root (capped at 255)

  std::size_t size() const { return dirId.size(); }
  std::string_view name(std::size_t i) const { return {names.data() + nameOff[i], nameOff[i + 1] - nameOff[i]}; }
  std::string_view lowerName(std::size_t i) const {
    return {lower.data() + lowerOff[i], lowerOff[i + 1] - lowerOff[i]};
  }
};

class ChunkBuilder;

class Index {
public:
  explicit Index(const QString &root, Options opts = {});
  ~Index();
  Index(const Index &) = delete;
  Index &operator=(const Index &) = delete;

  void start(); // returns immediately; the crawl runs in background threads
  void stop();
  bool done() const { return done_.load(); }
  bool truncated() const { return limit_.load(); } // maxEntries was reached
  std::size_t entryCount() const { return count_.load(); }
  const QString &root() const { return root_; }

  // Appends chunks published since `from`. Returns true when the crawl is finished and nothing more will come.
  bool collect(std::size_t from, std::vector<std::shared_ptr<const Chunk>> &out) const;
  void waitForMore(std::size_t have, std::chrono::milliseconds timeout) const;
  QString dirPath(std::uint32_t dirId) const;   // absolute path of a directory
  void publish(std::shared_ptr<const Chunk> c); // used by the crawler

private:
  struct DirRec {
    std::uint32_t parent;
    std::string name;
  };
  struct Work {
    std::string path;
    std::uint32_t dirId;
    std::uint8_t depth;
    bool hidden; // the directory is a dot-directory or lies inside one
  };
  void worker();
  void scanDir(const Work &w, std::vector<char> &buf, ChunkBuilder &cb, std::vector<Work> &found);
  bool skipDir(const std::string &childPath, const char *name, std::size_t len) const;
  std::uint32_t registerDir(std::uint32_t parent, std::string name);
  void markDone();

  QString root_;      // what the caller asked for
  QString crawlRoot_; // canonical root used for the crawl
  Options opts_;
  std::vector<std::thread> threads_;
  std::atomic<int> alive_{0};
  std::atomic<bool> stop_{false};
  std::atomic<bool> limit_{false};
  std::atomic<bool> done_{false};
  std::atomic<std::size_t> count_{0};
  bool started_ = false;

  mutable std::mutex mu_; // chunks_
  mutable std::condition_variable cv_;
  std::vector<std::shared_ptr<const Chunk>> chunks_;

  std::mutex qmu_; // work queue
  std::condition_variable qcv_;
  std::deque<Work> queue_;
  int active_ = 0;

  mutable std::mutex dirsMu_;
  std::vector<DirRec> dirs_;
};

struct Result {
  QString name;
  QString dir;  // relative to the search root ("" = the root itself)
  QString path; // absolute
  bool isDir = false;
  int score = 0;
};

struct Snapshot {
  std::vector<Result> top; // best results so far, best first
  std::uint64_t scanned = 0;
  std::uint64_t matches = 0;
  double ms = 0.0; // time since the query started
  bool crawlDone = false;
  bool final = false; // no more updates will follow
};

// One query over an index. Runs in its own thread; the callback is invoked from that thread.
class Search {
public:
  using Callback = std::function<void(const Snapshot &)>;
  Search(std::shared_ptr<Index> index, const QString &query, std::size_t topK, Callback cb);
  ~Search();
  void cancel();

private:
  void run(std::stop_token st);
  std::shared_ptr<Index> index_;
  QString query_;
  std::size_t topK_;
  Callback cb_;
  std::jthread thread_;
};
} // namespace mango::search