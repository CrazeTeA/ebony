#include <QDBusMessage>
#include <QTimer>
#include <functional>
#include <QDBusConnection>
#include <QDBusError>
#include <QDBusInterface>
#include <QDBusMessage>
#include <QUuid>
#include <QVariantMap>
#include "Udisks.hpp"
#include <QByteArrayList>
#include <QDBusArgument>
#include <QDBusConnection>
#include <QDBusInterface>
#include <QDBusMetaType>
#include <QDBusObjectPath>
#include <QDBusReply>
#include <QMap>
#include <QUuid>
#include <QVariantMap>

namespace mango::udisks {
namespace {
using Ifaces = QMap<QString, QVariantMap>;
using Managed = QMap<QDBusObjectPath, Ifaces>;

const QString kService = QStringLiteral("org.freedesktop.UDisks2");
const QString kRoot = QStringLiteral("/org/freedesktop/UDisks2");
const QString kBlock = QStringLiteral("org.freedesktop.UDisks2.Block");
const QString kFs = QStringLiteral("org.freedesktop.UDisks2.Filesystem");
const QString kDrive = QStringLiteral("org.freedesktop.UDisks2.Drive");

void registerTypes() {
  static const bool done = [] {
    qDBusRegisterMetaType<Ifaces>();
    qDBusRegisterMetaType<Managed>();
    return true;
  }();
  (void)done;
}

// A private connection for one call: it is closed at the end, so no thread shares a connection.
template <class F> auto withBus(F &&fn) {
  registerTypes();
  const QString name = QStringLiteral("ebony-udisks-") + QUuid::createUuid().toString(QUuid::Id128);
  auto result = [&] {
    QDBusConnection bus = QDBusConnection::connectToBus(QDBusConnection::SystemBus, name);
    return fn(bus);
  }();
  QDBusConnection::disconnectFromBus(name);
  return result;
}

QString cstr(const QVariant &bytes) { // "ay" arrives as a byte array that ends with a zero
  return QString::fromUtf8(bytes.toByteArray().constData());
}

// "aay" inside a{sv} stays a QDBusArgument: it has to be read by hand.
QByteArrayList byteArrays(const QVariant &v) {
  QByteArrayList list;
  if (v.canConvert<QDBusArgument>()) {
    const QDBusArgument arg = v.value<QDBusArgument>();
    arg >> list;
    return list;
  }
  return v.value<QByteArrayList>();
}
} // namespace

QList<Volume> removableVolumes() {
  return withBus([](QDBusConnection &bus) {
    QList<Volume> out;
    QDBusInterface om(kService, kRoot, QStringLiteral("org.freedesktop.DBus.ObjectManager"), bus);
    if (!om.isValid()) {
      return out;
    }
    const QDBusReply<Managed> reply = om.call(QStringLiteral("GetManagedObjects"));
    if (!reply.isValid()) {
      return out;
    }
    const Managed objs = reply.value();
    for (auto it = objs.cbegin(); it != objs.cend(); ++it) {
      const Ifaces &ifs = it.value();
      if (!ifs.contains(kBlock) || !ifs.contains(kFs)) {
        continue;
      }
      const QVariantMap blk = ifs.value(kBlock);
      if (blk.value(QStringLiteral("HintIgnore")).toBool()) {
        continue;
      }
      const QString drivePath = blk.value(QStringLiteral("Drive")).value<QDBusObjectPath>().path();
      const auto dit = objs.constFind(QDBusObjectPath(drivePath));
      if (dit == objs.cend() || !dit.value().contains(kDrive)) {
        continue;
      }
      const QVariantMap drv = dit.value().value(kDrive);
      if (!drv.value(QStringLiteral("Removable")).toBool()) {
        continue;
      }
      Volume v;
      v.object = it.key().path();
      v.drive = drivePath;
      v.device = cstr(blk.value(QStringLiteral("Device"))); // /dev/sdb1, the name QStorageInfo uses too
      v.label = blk.value(QStringLiteral("IdLabel")).toString();
      if (v.label.isEmpty()) {
        v.label = blk.value(QStringLiteral("HintName")).toString();
      }
      if (v.label.isEmpty()) {
        v.label = drv.value(QStringLiteral("Model")).toString().trimmed();
      }
      if (v.label.isEmpty()) {
        v.label = v.device.section(QLatin1Char('/'), -1);
      }
      const QByteArrayList mps = byteArrays(ifs.value(kFs).value(QStringLiteral("MountPoints")));
      if (!mps.isEmpty()) {
        v.mountPoint = QString::fromUtf8(mps.first().constData());
      }
      v.canPowerOff = drv.value(QStringLiteral("CanPowerOff")).toBool();
      out.push_back(v);
    }
    return out;
  });
}

QString mount(const QString &object, QString *error) {
  return withBus([&](QDBusConnection &bus) {
    QDBusInterface fs(kService, object, kFs, bus);
    if (!fs.isValid()) {
      if (error != nullptr) {
        *error = fs.lastError().message();
      }
      return QString();
    }
    const QDBusReply<QString> reply = fs.call(QStringLiteral("Mount"), QVariantMap());
    if (!reply.isValid()) {
      if (error != nullptr) {
        *error = reply.error().message();
      }
      return QString();
    }
    return reply.value();
  });
}

static bool callVoid(const QString &object, const QString &iface, const QString &method, QString *error) {
  const QString name = QStringLiteral("ebony-udisks-") + QUuid::createUuid().toString(QUuid::WithoutBraces);
  bool ok = false;
  {
    QDBusConnection bus = QDBusConnection::connectToBus(QDBusConnection::SystemBus, name);
    QDBusInterface i(QStringLiteral("org.freedesktop.UDisks2"), object, iface, bus);
    if (!i.isValid()) {
      if (error != nullptr) {
        *error = i.lastError().message();
      }
    } else {
      const QDBusMessage reply = i.call(method, QVariantMap());
      if (reply.type() == QDBusMessage::ErrorMessage) {
        if (error != nullptr) {
          *error = reply.errorMessage();
        }
      } else {
        ok = true;
      }
    }
  }
  QDBusConnection::disconnectFromBus(name);
  return ok;
}

bool unmount(const QString &object, QString *error) {
  return callVoid(object, QStringLiteral("org.freedesktop.UDisks2.Filesystem"), QStringLiteral("Unmount"), error);
}

bool powerOff(const QString &drive, QString *error) {
  return callVoid(drive, QStringLiteral("org.freedesktop.UDisks2.Drive"), QStringLiteral("PowerOff"), error);
}

namespace {
class Watcher : public QObject {
  Q_OBJECT
public:
  Watcher(QObject *parent, std::function<void()> onChange) : QObject(parent), onChange_(std::move(onChange)) {
    debounce_.setSingleShot(true);
    debounce_.setInterval(400); // one plug-in brings a whole bunch of signals
    connect(&debounce_, &QTimer::timeout, this, [this] { onChange_(); });
    QDBusConnection bus = QDBusConnection::systemBus();
    const QString svc = QStringLiteral("org.freedesktop.UDisks2");
    const QString om = QStringLiteral("org.freedesktop.DBus.ObjectManager");
    const QString root = QStringLiteral("/org/freedesktop/UDisks2");
    bus.connect(svc, root, om, QStringLiteral("InterfacesAdded"), this, SLOT(anyChange(QDBusMessage)));
    bus.connect(svc, root, om, QStringLiteral("InterfacesRemoved"), this, SLOT(anyChange(QDBusMessage)));
    bus.connect(svc, QString(), QStringLiteral("org.freedesktop.DBus.Properties"),
                QStringLiteral("PropertiesChanged"), this, SLOT(propsChanged(QDBusMessage)));
  }

private slots:
  void anyChange(const QDBusMessage &) { debounce_.start(); }
  void propsChanged(const QDBusMessage &msg) {
    const QList<QVariant> args = msg.arguments();
    if (!args.isEmpty() && args.first().toString().startsWith(QLatin1String("org.freedesktop.UDisks2."))) {
      debounce_.start();
    }
  }

private:
  std::function<void()> onChange_;
  QTimer debounce_;
};
} // namespace

void watch(QObject *parent, std::function<void()> onChange) {
  new Watcher(parent, std::move(onChange));
}
} // namespace mango::udisks

#include "Udisks.moc"
