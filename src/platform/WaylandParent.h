#pragma once
#include <wayland-client.h>
#include "glyph-foreign.h"
#include <cstring>
#include <string>

namespace glyph::platform {
// Dispatch only our own callbacks. SDL owns the display and the surface.
struct WaylandParent {
  wl_event_queue* queue = nullptr;
  zxdg_exporter_v2* exporter = nullptr;
  zxdg_exported_v2* exported = nullptr;
  std::string handle;

  static void global(void* data, wl_registry* registry, uint32_t name, const char* iface, uint32_t) {
    auto& self = *static_cast<WaylandParent*>(data);
    if (!self.exporter && !std::strcmp(iface, zxdg_exporter_v2_interface.name))
      self.exporter = static_cast<zxdg_exporter_v2*>(
          wl_registry_bind(registry, name, &zxdg_exporter_v2_interface, 1));
  }

  std::string bind(wl_display* display, wl_surface* surface) {
    if (!display || !surface || !(queue = wl_display_create_queue(display))) return {};
    auto wrapper = static_cast<wl_display*>(wl_proxy_create_wrapper(display));
    if (!wrapper) return {};
    wl_proxy_set_queue(reinterpret_cast<wl_proxy*>(wrapper), queue);
    auto registry = wl_display_get_registry(wrapper);
    wl_proxy_wrapper_destroy(wrapper);
    if (!registry) return {};
    static constexpr wl_registry_listener globals{global, [](void*, wl_registry*, uint32_t) {}};
    wl_registry_add_listener(registry, &globals, this);
    int status = wl_display_roundtrip_queue(display, queue);
    wl_registry_destroy(registry);
    if (status < 0 || !exporter) return {};
    exported = zxdg_exporter_v2_export_toplevel(exporter, surface);
    if (!exported) return {};
    static constexpr zxdg_exported_v2_listener listener{
      [](void* data, zxdg_exported_v2*, const char* id) {
        if (id && *id) static_cast<WaylandParent*>(data)->handle = std::string("wayland:") + id;
      }};
    zxdg_exported_v2_add_listener(exported, &listener, this);
    wl_display_roundtrip_queue(display, queue);
    return handle;
  }

  ~WaylandParent() {
    if (exported) zxdg_exported_v2_destroy(exported);
    if (exporter) zxdg_exporter_v2_destroy(exporter);
    if (queue) wl_event_queue_destroy(queue);
  }
};
}
