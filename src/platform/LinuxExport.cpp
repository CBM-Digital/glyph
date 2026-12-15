#include "platform/DesktopExport.h"
#include <gio/gio.h>
#include <gio/gunixfdlist.h>
#include <fcntl.h>
#include <unistd.h>
#include <SDL_syswm.h>
#undef None
#if defined(GLYPH_FOREIGN) && defined(SDL_VIDEO_DRIVER_WAYLAND)
#include "platform/WaylandParent.h"
#endif

namespace glyph::platform {
namespace {
constexpr auto service = "org.freedesktop.portal.Desktop";
constexpr auto object = "/org/freedesktop/portal/desktop";
constexpr auto chooser = "org.freedesktop.portal.FileChooser";
constexpr auto email = "org.freedesktop.portal.Email";
constexpr auto request = "org.freedesktop.portal.Request";

std::string uuid() {
  g_autofree char* id = g_uuid_string_random();
  return g_strdelimit(id, "-", '_');
}

bool mailHandler(GDBusConnection* bus) {
  // OpenURI v5 can query host support without launching anything.
  g_autoptr(GVariant) reply = g_dbus_connection_call_sync(bus, service, object,
      "org.freedesktop.portal.OpenURI", "SchemeSupported",
      g_variant_new("(sa{sv})", "mailto", nullptr), G_VARIANT_TYPE("(b)"),
      G_DBUS_CALL_FLAGS_NONE, 1500, nullptr, nullptr);
  if (reply) {
    gboolean supported;
    g_variant_get(reply, "(b)", &supported);
    return supported;
  }
  // A sandbox's local app database doesn't describe the host.
  if (g_file_test("/.flatpak-info", G_FILE_TEST_EXISTS) || g_getenv("SNAP")) return false;
  g_autoptr(GAppInfo) app = g_app_info_get_default_for_uri_scheme("mailto");
  return app != nullptr;
}

Result saveSelection(GVariant* options, const profile::Bytes& bytes) {
  g_auto(GStrv) uris = nullptr;
  if (!g_variant_lookup(options, "uris", "^as", &uris) || !uris[0] || uris[1])
    return Result::Failed;
  g_autofree char* host = nullptr;
  g_autofree char* path = g_filename_from_uri(uris[0], &host, nullptr);
  if (!path || (host && *host && g_ascii_strcasecmp(host, "localhost"))) return Result::Failed;
  return writePNG(path, bytes);
}

struct Portal final : DesktopExport {
#if defined(GLYPH_FOREIGN) && defined(SDL_VIDEO_DRIVER_WAYLAND)
  WaylandParent wayland;
#endif
  std::string parent;
  GDBusConnection* bus = nullptr;
  GMainContext* context = g_main_context_new();
  guint subscription = 0, ownerWatch = 0;
  std::string handle;
  std::shared_ptr<media::Transfer> done;
  profile::Bytes bytes;
  std::unique_ptr<ShareFile> file;
  gint64 deadline = 0;

  explicit Portal(SDL_Window* window) {
    SDL_SysWMinfo info{};
    SDL_VERSION(&info.version);
    if (!SDL_GetWindowWMInfo(window, &info)) return;
#if defined(GLYPH_FOREIGN) && defined(SDL_VIDEO_DRIVER_WAYLAND)
    if (info.subsystem == SDL_SYSWM_WAYLAND)
      parent = wayland.bind(info.info.wl.display, info.info.wl.surface);
#endif
#ifdef SDL_VIDEO_DRIVER_X11
    if (info.subsystem == SDL_SYSWM_X11) {
      char xid[32];
      g_snprintf(xid, sizeof(xid), "x11:%lx", info.info.x11.window);
      parent = xid;
    }
#endif
  }

  guint version(const char* iface) {
    g_autoptr(GVariant) reply = g_dbus_connection_call_sync(bus, service, object,
        "org.freedesktop.DBus.Properties", "Get", g_variant_new("(ss)", iface, "version"),
        G_VARIANT_TYPE("(v)"), G_DBUS_CALL_FLAGS_NONE, 1500, nullptr, nullptr);
    if (!reply) return 0;
    g_autoptr(GVariant) value = nullptr;
    g_variant_get(reply, "(v)", &value);
    return g_variant_is_of_type(value, G_VARIANT_TYPE_UINT32) ? g_variant_get_uint32(value) : 0;
  }

  unsigned routes() override {
    if (bus && g_dbus_connection_is_closed(bus)) g_clear_object(&bus);
    if (!bus) bus = g_bus_get_sync(G_BUS_TYPE_SESSION, nullptr, nullptr);
    if (!bus) return 0;
    unsigned mask = version(chooser) >= 1 ? media::File : 0;
    if ((g_dbus_connection_get_capabilities(bus) & G_DBUS_CAPABILITY_FLAGS_UNIX_FD_PASSING) &&
        version(email) >= 3 && mailHandler(bus)) mask |= media::Share;
    return mask;
  }

  void finish(Result result) {
    if (subscription) g_dbus_connection_signal_unsubscribe(bus, subscription);
    if (ownerWatch) g_dbus_connection_signal_unsubscribe(bus, ownerWatch);
    ownerWatch = subscription = 0;
    handle.clear();
    bytes = {};
    file.reset();
    done->result = result;
    done.reset();
  }

  void interrupt() {
    if (!done) return;
    if (!handle.empty())
      g_dbus_connection_call(bus, service, handle.c_str(), request, "Close", nullptr, nullptr,
                             G_DBUS_CALL_FLAGS_NO_AUTO_START, 1000, nullptr, nullptr, nullptr);
    finish(Result::Failed);
  }

  ~Portal() override {
    interrupt();
    g_clear_object(&bus);
    g_main_context_unref(context);
  }

  static void response(GDBusConnection*, const char*, const char* path, const char*, const char*,
                       GVariant* args, gpointer data) {
    auto& self = *static_cast<Portal*>(data);
    if (!self.done || self.handle != path) return;
    if (!g_variant_is_of_type(args, G_VARIANT_TYPE("(ua{sv})"))) return self.finish(Result::Failed);
    guint code;
    g_autoptr(GVariant) options = nullptr;
    g_variant_get(args, "(u@a{sv})", &code, &options);
    if (self.file) self.file->retain = code == 0;
    if (code) return self.finish(code == 1 ? Result::Cancelled : Result::Failed);
    self.finish(self.file ? Result::HandedOff : saveSelection(options, self.bytes));
  }

  void start(media::Route route, const profile::Bytes& png,
             std::shared_ptr<media::Transfer> transfer) override {
    if (!(routes() & route)) {
      transfer->result = Result::Unsupported;
      return;
    }
    done = transfer;
    bool share = route == media::Share;
    g_auto(GVariantDict) options;
    g_variant_dict_init(&options, nullptr);
    g_variant_dict_insert(&options, "handle_token", "s", uuid().c_str());
    g_autoptr(GUnixFDList) fds = nullptr;
    if (share) {
      file = std::make_unique<ShareFile>();
      if (!file->stage(fs::path(g_get_user_cache_dir()) / "glyph-png", uuid(), png))
        return finish(Result::Failed);
      int fd = open(file->path.c_str(), O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
      if (fd < 0) return finish(Result::Failed);
      fds = g_unix_fd_list_new_from_array(&fd, 1);
      gint32 index = 0;
      g_variant_dict_insert_value(&options, "attachment_fds",
          g_variant_new_fixed_array(G_VARIANT_TYPE_HANDLE, &index, 1, sizeof(index)));
    } else {
      bytes = png;
      g_variant_dict_insert(&options, "current_name", "s", "Glyph.png");
    }
    // Queue even an immediate Response until the actual returned path is known.
    g_main_context_push_thread_default(context);
    subscription = g_dbus_connection_signal_subscribe(bus, service, request, "Response", nullptr,
        nullptr, G_DBUS_SIGNAL_FLAGS_NONE, response, this, nullptr);
    ownerWatch = g_dbus_connection_signal_subscribe(bus, "org.freedesktop.DBus",
        "org.freedesktop.DBus", "NameOwnerChanged", "/org/freedesktop/DBus", service,
        G_DBUS_SIGNAL_FLAGS_NONE, [](GDBusConnection*, const char*, const char*, const char*,
                                    const char*, GVariant*, gpointer data) {
          auto& self = *static_cast<Portal*>(data);
          if (self.done) self.finish(Result::Failed);
        }, this, nullptr);
    g_main_context_pop_thread_default(context);
    auto params = share ? g_variant_new("(s@a{sv})", parent.c_str(), g_variant_dict_end(&options))
                        : g_variant_new("(ss@a{sv})", parent.c_str(), "Save PNG", g_variant_dict_end(&options));
    g_autoptr(GVariant) reply = g_dbus_connection_call_with_unix_fd_list_sync(bus, service, object,
        share ? email : chooser, share ? "ComposeEmail" : "SaveFile", params, G_VARIANT_TYPE("(o)"),
        G_DBUS_CALL_FLAGS_NONE, 3000, fds, nullptr, nullptr, nullptr);
    if (!reply) return finish(Result::Failed);
    const char* path;
    g_variant_get(reply, "(&o)", &path);
    handle = path;
    if (file) file->retain = true;
    deadline = g_get_monotonic_time() + 300 * G_TIME_SPAN_SECOND;
  }

  void poll() override {
    while (done && g_main_context_iteration(context, false)) {}
    if (done && (g_dbus_connection_is_closed(bus) || g_get_monotonic_time() >= deadline)) interrupt();
  }
};
}
std::unique_ptr<DesktopExport> desktopExport(SDL_Window* window) {
  return std::make_unique<Portal>(window);
}
}
