#pragma once
#include "Plugins.hpp"
#include <QByteArray>
#include <QElapsedTimer>
#include <QJsonArray>
#include <QJsonObject>
#include <QJsonValue>
#include <QList>
#include <QObject>
#include <QProcess>
#include <initializer_list>
#include <utility>

// A JSON object from {"key", value} pairs (the keys are plain ASCII).
inline QJsonObject jsonObject(std::initializer_list<std::pair<const char *, QJsonValue>> pairs) {
  QJsonObject o;
  for (const auto &kv : pairs) {
    o.insert(QString::fromLatin1(kv.first), kv.second);
  }
  return o;
}

// The background program of an action plugin ([service] in plugin.ini). It runs in the sandbox and talks to
// Ebony in JSON lines on stdin / stdout (protocol 1, see docs/PLUGINS.md). Ebony sends the events the plugin
// asked for; the plugin sends requests, and only the methods it was allowed are answered.
class PluginService : public QObject {
  Q_OBJECT
public:
  PluginService(const mango::plugins::Manifest &m, QObject *parent);
  ~PluginService() override;

  void start();
  void stop(); // says "shutdown", gives it a second, then kills it; the object deletes itself afterwards
  bool wants(const QString &event) const { return m_.service.events.contains(event); }
  bool allows(const QString &method) const { return m_.service.api.contains(method); }
  void sendEvent(const QString &event, const QJsonObject &data);
  void respond(qint64 id, bool ok, const QJsonValue &value);

signals:
  void request(const QString &pluginId, qint64 id, const QString &method, const QJsonObject &params);
  void problem(const QString &text);

private:
  void onReadyRead();
  void onFinished(int code, QProcess::ExitStatus status);
  void handleLine(const QByteArray &line);
  void send(const QJsonObject &o);

  mango::plugins::Manifest m_;
  QProcess *proc_ = nullptr;
  QByteArray buf_;
  QByteArray errTail_;
  bool stopping_ = false;
  QList<qint64> restarts_; // seconds of the last restarts
  QElapsedTimer window_;
  int count_ = 0; // requests in the current second
};