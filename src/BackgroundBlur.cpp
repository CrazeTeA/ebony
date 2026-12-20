#include "BackgroundBlur.hpp"

#ifdef EBONY_HAS_BLUR_PROTOCOL

#include <QEvent>
#include <QGuiApplication>
#include <QSize>
#include <QTimer>
#include <QWidget>
#include <QWindow>
#include <QtWaylandClient/QWaylandClientExtension>
#include <qpa/qplatformwindow_p.h>
#include <wayland-client-protocol.h>

#include <memory>

#include "qwayland-ext-background-effect-v1.h"

namespace {

class Manager : public QWaylandClientExtensionTemplate<Manager>,
                public QtWayland::ext_background_effect_manager_v1 {
  Q_OBJECT
 public:
  Manager() : QWaylandClientExtensionTemplate<Manager>(1) { initialize(); }
  bool canBlur() const { return isActive() && (caps_ & capability_blur) != 0; }

 signals:
  void capsChanged();

 protected:
  void ext_background_effect_manager_v1_capabilities(uint32_t flags) override {
    caps_ = flags;
    emit capsChanged();
  }

 private:
  uint32_t caps_ = 0;
};

class Effect : public QtWayland::ext_background_effect_surface_v1 {
 public:
  explicit Effect(::ext_background_effect_surface_v1 *object)
      : QtWayland::ext_background_effect_surface_v1(object) {}
  ~Effect() {
    if (isInitialized()) destroy();
  }
};

// One per window: keeps the blur region equal to the window and makes it again when the surface is recreated.
class Controller : public QObject {
  Q_OBJECT
 public:
  Controller(QWidget *window, Manager *manager) : QObject(window), window_(window), manager_(manager) {
    window->installEventFilter(this);
    connect(manager, &Manager::capsChanged, this, &Controller::apply);
    connect(manager, &QWaylandClientExtension::activeChanged, this, &Controller::apply);
  }

  void setEnabled(bool on) {
    wanted_ = on;
    if (on) {
      enabled_ = true;
      apply();
      return;
    }
    // The theme reveal still shows the old glass look: the blur goes away only when it is over.
    QTimer::singleShot(1000, this, [this] {
      if (!wanted_ && enabled_) {
        enabled_ = false;
        apply();
      }
    });
  }

  bool eventFilter(QObject *watched, QEvent *event) override {
    if (watched == window_) {
      const QEvent::Type type = event->type();
      if (type == QEvent::Show || type == QEvent::Resize || type == QEvent::PlatformSurface) {
        QMetaObject::invokeMethod(this, &Controller::apply, Qt::QueuedConnection);
      }
    }
    return false;
  }

  void apply() {
    QWindow *handle = window_->windowHandle();
    auto *native = handle ? handle->nativeInterface<QNativeInterface::Private::QWaylandWindow>() : nullptr;
    ::wl_surface *surface = native ? native->surface() : nullptr;
    if (!enabled_ || surface == nullptr || !manager_->canBlur()) {
      effect_.reset();
      surface_ = nullptr;
      return;
    }
    const QSize size = window_->frameSize();
    if (surface == surface_ && size == size_) return;
    if (surface != surface_) {
      effect_ = std::make_unique<Effect>(manager_->get_background_effect(surface));
      surface_ = surface;
    }
    auto *app = qGuiApp->nativeInterface<QNativeInterface::QWaylandApplication>();
    if (app == nullptr || app->compositor() == nullptr) return;
    ::wl_region *region = wl_compositor_create_region(app->compositor());
    wl_region_add(region, 0, 0, size.width(), size.height());
    effect_->set_blur_region(region);
    wl_region_destroy(region);
    size_ = size;
    window_->update(); // the request takes effect with the next commit of the surface
  }

 private:
  QWidget *window_;
  Manager *manager_;
  bool enabled_ = false;
  bool wanted_ = false;
  ::wl_surface *surface_ = nullptr;
  QSize size_;
  std::unique_ptr<Effect> effect_;
};

} // namespace

namespace mango::blur {

void sync(QWidget *window, bool enable) {
  if (window == nullptr || !QGuiApplication::platformName().startsWith(QStringLiteral("wayland"))) return;
  static Manager *manager = [] {
    auto *m = new Manager;
    m->setParent(qApp);
    return m;
  }();
  auto *controller = window->findChild<Controller *>(QString(), Qt::FindDirectChildrenOnly);
  if (controller == nullptr) {
    if (!enable) return;
    controller = new Controller(window, manager);
  }
  controller->setEnabled(enable);
}

} // namespace mango::blur

#include "BackgroundBlur.moc"

#else // no protocol support at build time

#include <QWidget>

namespace mango::blur {

void sync(QWidget *, bool) {}

} // namespace mango::blur

#endif
