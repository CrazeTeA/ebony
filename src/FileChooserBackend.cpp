#include "FileChooserBackend.hpp"
#include <QDBusArgument>
#include <QDBusConnection>
#include <QDBusMessage>
#include <QDBusMetaType>
#include <QDebug>
#include <QFileInfo>
#include <QUrl>

namespace {
// a(sa(us)): a file filter of the portal: a name and rules (0 = glob pattern, 1 = MIME type).
struct DBusRule {
  uint type = 0;
  QString pattern;
};
struct DBusFilter {
  QString name;
  QList<DBusRule> rules;
};

QDBusArgument &operator<<(QDBusArgument &a, const DBusRule &r) {
  a.beginStructure();
  a << r.type << r.pattern;
  a.endStructure();
  return a;
}
const QDBusArgument &operator>>(const QDBusArgument &a, DBusRule &r) {
  a.beginStructure();
  a >> r.type >> r.pattern;
  a.endStructure();
  return a;
}
QDBusArgument &operator<<(QDBusArgument &a, const DBusFilter &f) {
  a.beginStructure();
  a << f.name << f.rules;
  a.endStructure();
  return a;
}
const QDBusArgument &operator>>(const QDBusArgument &a, DBusFilter &f) {
  a.beginStructure();
  a >> f.name >> f.rules;
  a.endStructure();
  return a;
}

QVariant get(const QVariantMap &m, const char *key) { return m.value(QString::fromLatin1(key)); }

// "ay": a path with a trailing NUL byte.
QString pathOf(const QVariant &v) { return QString::fromUtf8(v.toByteArray().constData()); }

PickerOptions parse(PickerOptions::Kind kind, const QString &title, const QVariantMap &opt) {
  PickerOptions o;
  o.kind = kind;
  o.title = title;
  o.acceptLabel = get(opt, "accept_label").toString();
  o.multiple = get(opt, "multiple").toBool();
  o.directory = get(opt, "directory").toBool();
  o.currentName = get(opt, "current_name").toString();
  o.currentFolder = pathOf(get(opt, "current_folder"));
  const QString file = pathOf(get(opt, "current_file"));
  if (!file.isEmpty()) {
    if (o.currentName.isEmpty()) {
      o.currentName = QFileInfo(file).fileName();
    }
    if (o.currentFolder.isEmpty()) {
      o.currentFolder = QFileInfo(file).absolutePath();
    }
  }
  const QList<DBusFilter> filters = qdbus_cast<QList<DBusFilter>>(get(opt, "filters"));
  for (const DBusFilter &f : filters) {
    PickerFilter pf;
    pf.name = f.name;
    for (const DBusRule &r : f.rules) {
      pf.rules.push_back({r.type, r.pattern});
    }
    o.filters.push_back(pf);
  }
  const DBusFilter cur = qdbus_cast<DBusFilter>(get(opt, "current_filter"));
  for (int i = 0; i < filters.size() && !cur.name.isEmpty(); ++i) {
    if (filters[i].name == cur.name) {
      o.currentFilter = i;
    }
  }
  if (kind == PickerOptions::Kind::SaveFiles) {
    const QByteArrayList names = qdbus_cast<QByteArrayList>(get(opt, "files"));
    for (const QByteArray &b : names) {
      o.fileNames << QString::fromUtf8(b.constData());
    }
  }
  return o;
}

DBusFilter toDBus(const PickerFilter &f) {
  DBusFilter d;
  d.name = f.name;
  for (const PickerRule &r : f.rules) {
    d.rules.push_back({r.type, r.pattern});
  }
  return d;
}
} // namespace

PortalRequest::PortalRequest(QDialog *dlg) : QObject(dlg), dlg_(dlg) {}

void PortalRequest::Close() {
  closed_ = true;
  if (dlg_ != nullptr) {
    dlg_->reject();
  }
}

FileChooserBackend::FileChooserBackend(QObject *parent) : QObject(parent) {}

bool FileChooserBackend::start() {
  qDBusRegisterMetaType<DBusRule>();
  qDBusRegisterMetaType<QList<DBusRule>>();
  qDBusRegisterMetaType<DBusFilter>();
  qDBusRegisterMetaType<QList<DBusFilter>>();
  QDBusConnection bus = QDBusConnection::sessionBus();
  if (!bus.isConnected()) {
    return false;
  }
  if (!bus.registerObject(QStringLiteral("/org/freedesktop/portal/desktop"), this, QDBusConnection::ExportAllSlots)) {
    return false;
  }
  if (!bus.registerService(QStringLiteral("org.freedesktop.impl.portal.desktop.ebony"))) {
    qWarning() << "ebony: the file chooser name is owned by another process";
    return false;
  }
  return true;
}

void FileChooserBackend::OpenFile(const QDBusObjectPath &handle, const QString &, const QString &, const QString &title,
                                  const QVariantMap &options) {
  run(PickerOptions::Kind::Open, handle, title, options);
}

void FileChooserBackend::SaveFile(const QDBusObjectPath &handle, const QString &, const QString &, const QString &title,
                                  const QVariantMap &options) {
  run(PickerOptions::Kind::Save, handle, title, options);
}

void FileChooserBackend::SaveFiles(const QDBusObjectPath &handle, const QString &, const QString &, const QString &title,
                                   const QVariantMap &options) {
  run(PickerOptions::Kind::SaveFiles, handle, title, options);
}

void FileChooserBackend::run(PickerOptions::Kind kind, const QDBusObjectPath &handle, const QString &title,
                             const QVariantMap &options) {
  setDelayedReply(true); // the reply comes when the dialog is closed
  const QDBusMessage call = message();
  QDBusConnection bus = connection();
  const PickerOptions o = parse(kind, title, options);

  auto *dlg = new PickerDialog(o);
  auto *req = new PortalRequest(dlg);
  const QString reqPath = handle.path();
  bus.registerObject(reqPath, req, QDBusConnection::ExportAllSlots);
  ++open_;

  connect(dlg, &QDialog::finished, this, [this, dlg, req, call, bus, reqPath, o](int result) mutable {
    // 0 = chosen, 1 = the user cancelled, 2 = the request was closed by the portal
    const uint response = result == QDialog::Accepted ? 0u : (req->closed() ? 2u : 1u);
    QVariantMap results;
    if (response == 0) {
      QStringList uris;
      const QStringList chosen = dlg->chosen();
      for (const QString &p : chosen) {
        uris << QUrl::fromLocalFile(p).toString(QUrl::FullyEncoded);
      }
      results.insert(QStringLiteral("uris"), uris);
      const int idx = dlg->filterIndex();
      if (idx >= 0 && idx < o.filters.size()) {
        results.insert(QStringLiteral("current_filter"), QVariant::fromValue(toDBus(o.filters[idx])));
      }
    }
    QDBusMessage reply = call.createReply();
    reply << response << results;
    bus.send(reply);
    bus.unregisterObject(reqPath);
    dlg->deleteLater();
    --open_;
  });
  dlg->show();
  dlg->raise();
  dlg->activateWindow();
}