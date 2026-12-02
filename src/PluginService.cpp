#include "PluginService.hpp"
#include <QDateTime>
#include <QJsonDocument>
#include <QSettings>
#include <QStandardPaths>
#include <QTimer>

namespace {
constexpr qsizetype kMaxLine = 1 << 20; // a longer line is a broken or hostile plugin
constexpr int kMaxRequestsPerSecond = 30;
constexpr int kMaxRestarts = 3; // within a minute
} // namespace

PluginService::PluginService(const mango::plugins::Manifest &m, QObject *parent) : QObject(parent), m_(m) {}

PluginService::~PluginService() {
  if (proc_ != nullptr && proc_->state() != QProcess::NotRunning) {
    proc_->kill();
    proc_->waitForFinished(500);
  }
}

void PluginService::start() {
  if (stopping_) {
    return;
  }
  buf_.clear();
  errTail_.clear();
  const QString program = m_.service.programPath.isEmpty() ? m_.service.argv.first() : m_.service.programPath;
  QStringList args;
  for (int i = 1; i < m_.service.argv.size(); ++i) {
    QString w = m_.service.argv[i];
    w.replace(QLatin1String("{plugin}"), m_.dir);
    args << w;
  }
  const QString bwrap = QStandardPaths::findExecutable(QStringLiteral("bwrap"));
  QString exe;
  QStringList full;
  if (!bwrap.isEmpty()) {
    mango::plugins::Manifest sm = m_; // a service has no selection and no folder: only its own folder and /tmp
    sm.fsRead = QStringLiteral("none");
    sm.fsWrite = QStringLiteral("none");
    exe = bwrap;
    full = mango::plugins::sandboxArgs(sm, mango::plugins::Context());
    full << QStringLiteral("--") << program;
    full += args;
  } else if (QSettings().value(QStringLiteral("plugins/allowUnsandboxed"), false).toBool()) {
    exe = program;
    full = args;
  } else {
    emit problem(tr("%1: bubblewrap (bwrap) is not installed, so the service cannot run safely.").arg(m_.name));
    return;
  }

  proc_ = new QProcess(this);
  proc_->setProgram(exe);
  proc_->setArguments(full);
  proc_->setProcessChannelMode(QProcess::SeparateChannels);
  if (bwrap.isEmpty()) {
    proc_->setWorkingDirectory(m_.dir);
  }
  connect(proc_, &QProcess::readyReadStandardOutput, this, &PluginService::onReadyRead);
  connect(proc_, &QProcess::readyReadStandardError, this, [this] {
    errTail_.append(proc_->readAllStandardError());
    if (errTail_.size() > 4096) {
      errTail_ = errTail_.right(4096);
    }
  });
  connect(proc_, &QProcess::started, this, [this] {
    send(jsonObject({{"type", QStringLiteral("hello")},
                     {"protocol", 1},
                     {"app", QStringLiteral("ebony")},
                     {"version", QString::fromLatin1(EBONY_VERSION)},
                     {"plugin", m_.id},
                     {"events", QJsonArray::fromStringList(m_.service.events)},
                     {"api", QJsonArray::fromStringList(m_.service.api)}}));
  });
  connect(proc_, &QProcess::errorOccurred, this, [this](QProcess::ProcessError e) {
    if (e == QProcess::FailedToStart) {
      emit problem(tr("%1: the service could not start (%2)")
                       .arg(m_.name, proc_ != nullptr ? proc_->errorString() : QString()));
    }
  });
  connect(proc_, &QProcess::finished, this, &PluginService::onFinished);
  proc_->start();
}

void PluginService::stop() {
  stopping_ = true;
  if (proc_ == nullptr || proc_->state() == QProcess::NotRunning) {
    deleteLater();
    return;
  }
  send(jsonObject({{"type", QStringLiteral("shutdown")}}));
  proc_->closeWriteChannel();
  QTimer::singleShot(1000, proc_, [p = proc_] {
    if (p->state() != QProcess::NotRunning) {
      p->kill();
    }
  });
}

void PluginService::onFinished(int, QProcess::ExitStatus) {
  QProcess *p = proc_;
  proc_ = nullptr;
  const QStringList lines = QString::fromUtf8(errTail_).split(QLatin1Char('\n'), Qt::SkipEmptyParts);
  const QString last = lines.isEmpty() ? QString() : lines.last().trimmed().left(200);
  if (p != nullptr) {
    p->deleteLater();
  }
  if (stopping_) {
    deleteLater();
    return;
  }
  const qint64 now = QDateTime::currentSecsSinceEpoch();
  while (!restarts_.isEmpty() && now - restarts_.first() > 60) {
    restarts_.removeFirst();
  }
  if (restarts_.size() >= kMaxRestarts) {
    emit problem(last.isEmpty() ? tr("%1: the service keeps stopping and was switched off").arg(m_.name)
                                : tr("%1: the service keeps stopping and was switched off (%2)").arg(m_.name, last));
    return;
  }
  restarts_.append(now);
  QTimer::singleShot(1000, this, &PluginService::start);
}

void PluginService::send(const QJsonObject &o) {
  if (proc_ == nullptr || proc_->state() != QProcess::Running) {
    return;
  }
  if (proc_->bytesToWrite() > (1 << 20)) {
    return; // the plugin does not read its input: drop instead of piling up memory
  }
  QByteArray line = QJsonDocument(o).toJson(QJsonDocument::Compact);
  line.append('\n');
  proc_->write(line);
}

void PluginService::sendEvent(const QString &event, const QJsonObject &data) {
  send(jsonObject({{"type", QStringLiteral("event")}, {"event", event}, {"data", data}}));
}

void PluginService::respond(qint64 id, bool ok, const QJsonValue &value) {
  QJsonObject o = jsonObject({{"type", QStringLiteral("response")}, {"id", id}, {"ok", ok}});
  o.insert(ok ? QStringLiteral("result") : QStringLiteral("error"), value);
  send(o);
}

void PluginService::onReadyRead() {
  buf_.append(proc_->readAllStandardOutput());
  for (;;) {
    const qsizetype nl = buf_.indexOf('\n');
    if (nl < 0) {
      break;
    }
    const QByteArray line = buf_.left(nl);
    buf_.remove(0, nl + 1);
    if (!line.trimmed().isEmpty()) {
      handleLine(line);
    }
  }
  if (buf_.size() > kMaxLine) {
    buf_.clear();
    stopping_ = true; // no restart: it would do the same again
    emit problem(tr("%1: the service sent a line that is too long and was stopped").arg(m_.name));
    proc_->kill();
  }
}

void PluginService::handleLine(const QByteArray &line) {
  const QJsonDocument doc = QJsonDocument::fromJson(line);
  if (!doc.isObject()) {
    return;
  }
  const QJsonObject o = doc.object();
  if (o.value(QStringLiteral("type")).toString() != QLatin1String("request")) {
    return;
  }
  const qint64 id = static_cast<qint64>(o.value(QStringLiteral("id")).toDouble(-1));
  if (!window_.isValid() || window_.elapsed() > 1000) {
    window_.start();
    count_ = 0;
  }
  if (++count_ > kMaxRequestsPerSecond) {
    respond(id, false, tr("too many requests"));
    return;
  }
  emit request(m_.id, id, o.value(QStringLiteral("method")).toString(),
               o.value(QStringLiteral("params")).toObject());
}