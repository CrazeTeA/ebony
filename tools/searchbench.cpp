// Benchmark for the search engine: searchbench <dir> <query> [query...]
// 1) the first query runs while the crawl is still in progress (cold start, streaming);
// 2) every query is then repeated on the finished index (best of 5).
#include "SearchEngine.hpp"
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <mutex>

using namespace mango::search;

namespace {
struct Run {
  double firstMs = -1; // time to the first result
  Snapshot last;
};

Run runQuery(const std::shared_ptr<Index> &index, const QString &query) {
  std::mutex m;
  std::condition_variable cv;
  bool finalSeen = false;
  Run run;
  Search s(index, query, 200, [&](const Snapshot &snap) {
    std::lock_guard lk(m);
    if (run.firstMs < 0 && !snap.top.empty()) {
      run.firstMs = snap.ms;
    }
    run.last = snap;
    if (snap.final) {
      finalSeen = true;
      cv.notify_all();
    }
  });
  std::unique_lock lk(m);
  while (!cv.wait_for(lk, std::chrono::seconds(1), [&] { return finalSeen; })) {
    std::fprintf(stderr, "  ... %zu entries indexed, %zu results so far\n", index->entryCount(),
                 run.last.top.size());
  }
  return run;
}

void show(const Run &r, int rows) {
  for (int i = 0; i < rows && i < static_cast<int>(r.last.top.size()); ++i) {
    const Result &x = r.last.top[static_cast<std::size_t>(i)];
    std::printf("    %5d  %s%s%s\n", x.score, x.dir.toLocal8Bit().constData(), x.dir.isEmpty() ? "" : "/",
                x.name.toLocal8Bit().constData());
  }
}
} // namespace

int main(int argc, char **argv) {
  if (argc < 3) {
    std::fprintf(stderr, "usage: searchbench <dir> <query> [query...]\n");
    return 2;
  }
  auto index = std::make_shared<Index>(QString::fromLocal8Bit(argv[1]), Options{});
  index->start();

  const Run cold = runQuery(index, QString::fromLocal8Bit(argv[2]));
  std::printf("cold (crawl running): \"%s\"\n", argv[2]);
  std::printf("  first result after %.1f ms, finished after %.1f ms\n", cold.firstMs, cold.last.ms);
  std::printf("  entries indexed: %zu%s, matches: %llu\n", index->entryCount(), index->truncated() ? " (limit hit)" : "",
              static_cast<unsigned long long>(cold.last.matches));
  show(cold, 5);

  std::printf("warm (index in memory), best of 5:\n");
  for (int i = 2; i < argc; ++i) {
    double best = 1e18;
    Run keep;
    for (int k = 0; k < 5; ++k) {
      Run r = runQuery(index, QString::fromLocal8Bit(argv[i]));
      if (r.last.ms < best) {
        best = r.last.ms;
        keep = std::move(r);
      }
    }
    std::printf("  \"%s\": %.2f ms, %llu matches\n", argv[i], best,
                static_cast<unsigned long long>(keep.last.matches));
    show(keep, 3);
  }
  return 0;
}