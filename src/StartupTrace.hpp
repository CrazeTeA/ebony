#pragma once
#include <QDebug>
#include <QElapsedTimer>

// EBONY_TRACE_STARTUP=1 prints how long each step of the start takes (+ time since the previous mark).
namespace startup {
inline void mark(const char *what) {
  static const bool on = qEnvironmentVariableIsSet("EBONY_TRACE_STARTUP");
  if (!on) {
    return;
  }
  static QElapsedTimer total = [] {
    QElapsedTimer t;
    t.start();
    return t;
  }();
  static qint64 prev = 0;
  const qint64 now = total.elapsed();
  qInfo("startup:   %5lld ms  (+%lld)  %s", static_cast<long long>(now), static_cast<long long>(now - prev), what);
  prev = now;
}
} // namespace startup
