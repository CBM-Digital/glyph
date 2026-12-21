#include "platform/DesktopExport.h"
#include <gio/gio.h>
#include <gio/gunixfdlist.h>
#include <fcntl.h>
#include <functional>
#include <algorithm>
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

struct ContextScope {
  GMainContext* context;
  explicit ContextScope(GMainContext* c) : context(c) { g_main_context_push_thread_default(c); }
  ~ContextScope() { g_main_context_pop_thread_default(context); }
};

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

  // All callbacks run on this private context, pumped by poll(). Generation
  // checks also reject completions already queued when a probe is cancelled.
  GCancellable* cancel = g_cancellable_new();
  unsigned generation = 0, outstanding = 0;
  unsigned available = 0, pending = 0;
  std::string owner;
  media::Route activating = media::None;

  using Reply = std::function<void(GVariant*)>;
  struct Call {
    Portal& portal;
    unsigned generation;
    Reply reply;
  };

  void call(const char* iface, const char* method, GVariant* args, const GVariantType* type,
            Reply reply, GUnixFDList* fds = nullptr) {
    ++outstanding;
    g_dbus_connection_call_with_unix_fd_list(bus, owner.c_str(), object, iface, method, args,
        type, G_DBUS_CALL_FLAGS_NO_AUTO_START, 3000, fds, cancel,
        [](GObject* source, GAsyncResult* result, gpointer data) {
          std::unique_ptr<Call> call(static_cast<Call*>(data));
          g_autoptr(GVariant) value = g_dbus_connection_call_with_unix_fd_list_finish(
              G_DBUS_CONNECTION(source), nullptr, result, nullptr);
          auto& self = call->portal;
          --self.outstanding;
          if (self.generation == call->generation) call->reply(value);
        }, new Call{*this, generation, std::move(reply)});
  }

  void invalidate() {
    ++generation;
    g_cancellable_cancel(cancel);
    g_clear_object(&cancel);
    cancel = g_cancellable_new();
    available = pending = 0;
    interrupt();
  }

  void connect() {
    pending = media::File | media::Share;
    ++outstanding;
    g_bus_get(G_BUS_TYPE_SESSION, cancel, [](GObject*, GAsyncResult* result, gpointer data) {
      auto& self = *static_cast<Portal*>(data);
      --self.outstanding;
      self.bus = g_bus_get_finish(result, nullptr);
      if (!self.bus || !self.pending) {
        g_clear_object(&self.bus);
        self.pending = 0;
        return;
      }
      g_dbus_connection_set_exit_on_close(self.bus, false);
      self.ownerWatch = g_bus_watch_name_on_connection(self.bus, service, G_BUS_NAME_WATCHER_FLAGS_AUTO_START,
          [](GDBusConnection*, const char*, const char* name, gpointer data) {
            auto& portal = *static_cast<Portal*>(data);
            portal.invalidate();
            portal.owner = name;
            portal.discover();
          },
          [](GDBusConnection*, const char*, gpointer data) {
            auto& portal = *static_cast<Portal*>(data);
            portal.invalidate();
            portal.owner.clear();
          }, data, nullptr);
    }, this);
  }

  void resolved(media::Route route, bool supported) {
    pending &= ~route;
    if (supported) available |= route;
    else available &= ~route;
    if (activating != route) return;
    activating = media::None;
    if (supported) dispatch(route);
    else finish(Result::Unsupported);
  }

  void mailHandler() {
    call("org.freedesktop.portal.OpenURI", "SchemeSupported",
         g_variant_new("(sa{sv})", "mailto", nullptr), G_VARIANT_TYPE("(b)"),
         [this](GVariant* reply) {
           if (reply) {
             gboolean supported;
             g_variant_get(reply, "(b)", &supported);
             return resolved(media::Share, supported);
           }
           // Older portals lack SchemeSupported. GIO's local app database
           // can involve disk I/O, and cannot describe a sandbox's host.
           ++outstanding;
           auto* task = g_task_new(nullptr, cancel, [](GObject*, GAsyncResult* result, gpointer data) {
             auto& self = *static_cast<Portal*>(data);
             --self.outstanding;
             if (g_task_get_cancellable(G_TASK(result)) == self.cancel)
               self.resolved(media::Share, g_task_propagate_boolean(G_TASK(result), nullptr));
           }, this);
           g_task_set_return_on_cancel(task, true);
           g_task_run_in_thread(task, [](GTask* task, gpointer, gpointer, GCancellable*) {
             g_autoptr(GAppInfo) app = nullptr;
             if (!g_file_test("/.flatpak-info", G_FILE_TEST_EXISTS) && !g_getenv("SNAP"))
               app = g_app_info_get_default_for_uri_scheme("mailto");
             g_task_return_boolean(task, app != nullptr);
           });
           g_object_unref(task);
         });
  }

  void probe(media::Route route) {
    pending |= route;
    call("org.freedesktop.DBus.Properties", "Get",
         g_variant_new("(ss)", route == media::File ? chooser : email, "version"),
         G_VARIANT_TYPE("(v)"), [this, route](GVariant* reply) {
           g_autoptr(GVariant) value = nullptr;
           if (reply) g_variant_get(reply, "(v)", &value);
           guint version = value && g_variant_is_of_type(value, G_VARIANT_TYPE_UINT32)
               ? g_variant_get_uint32(value) : 0;
           if (route == media::File) resolved(route, version >= 1);
           else if (version >= 3) mailHandler();
           else resolved(route, false);
         });
  }

  void discover() {
    probe(media::File);
    if (g_dbus_connection_get_capabilities(bus) & G_DBUS_CAPABILITY_FLAGS_UNIX_FD_PASSING)
      probe(media::Share);
    else resolved(media::Share, false);
  }

  unsigned routes() override { return available; }

  void updateRoutes(media::PngExport& png, bool fresh) override {
    if (fresh && !done) {
      ContextScope scope(context);
      if (!bus && !pending) connect();
      else if (!owner.empty()) {
        invalidate();
        discover();
      }
    }
    png.setRoutes(available, pending != 0);
  }

  bool checkingActivation() const override { return activating != media::None; }

  void cancelActivation() override {
    if (activating == media::None) return;
    ContextScope scope(context);
    finish(Result::Cancelled);
    invalidate();
    if (!owner.empty()) discover();
  }

  GVariant* early = nullptr;
  bool opening = false;

  void finish(Result result) {
    if (subscription) g_dbus_connection_signal_unsubscribe(bus, subscription);
    subscription = 0;
    activating = media::None;
    opening = false;
    g_clear_pointer(&early, g_variant_unref);
    handle.clear();
    bytes = {};
    file.reset();
    done->result = result;
    done.reset();
  }

  void interrupt() {
    if (!done) return;
    if (!handle.empty())
      g_dbus_connection_call(bus, owner.c_str(), handle.c_str(), request, "Close", nullptr, nullptr,
                             G_DBUS_CALL_FLAGS_NO_AUTO_START, 1000, nullptr, nullptr, nullptr);
    finish(Result::Failed);
  }

  void disconnect() {
    invalidate();
    if (ownerWatch) g_bus_unwatch_name(ownerWatch);
    ownerWatch = 0;
    owner.clear();
    g_clear_object(&bus);
  }

  ~Portal() override {
    {
      ContextScope scope(context);
      disconnect();
      // Retire cancelled callbacks before their user data disappears.
      while (outstanding) g_main_context_iteration(context, true);
    }
    g_clear_object(&cancel);
    g_main_context_unref(context);
  }

  static void response(GDBusConnection*, const char*, const char* path, const char*, const char*,
                       GVariant* args, gpointer data) {
    auto& self = *static_cast<Portal*>(data);
    if (!self.done || self.handle != path) return;
    if (self.opening) {
      if (!self.early) self.early = g_variant_ref(args);
      return;
    }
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
    if (done || !(available & route)) {
      transfer->result = Result::Unsupported;
      return;
    }
    done = transfer;
    activating = route;
    bytes = png;
    ContextScope scope(context);
    probe(route);
  }

  void dispatch(media::Route route) {
    bool share = route == media::Share;
    g_auto(GVariantDict) options;
    g_variant_dict_init(&options, nullptr);
    auto token = uuid();
    g_variant_dict_insert(&options, "handle_token", "s", token.c_str());
    g_autoptr(GUnixFDList) fds = nullptr;
    if (share) {
      file = std::make_unique<ShareFile>();
      if (!file->stage(fs::path(g_get_user_cache_dir()) / "glyph-png", uuid(), bytes))
        return finish(Result::Failed);
      int fd = open(file->path.c_str(), O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
      if (fd < 0) return finish(Result::Failed);
      fds = g_unix_fd_list_new_from_array(&fd, 1);
      gint32 index = 0;
      g_variant_dict_insert_value(&options, "attachment_fds",
          g_variant_new_fixed_array(G_VARIANT_TYPE_HANDLE, &index, 1, sizeof(index)));
    } else {
      g_variant_dict_insert(&options, "current_name", "s", "Glyph.png");
    }
    // A portal may signal before replying. Buffer only our token's response
    // and verify the actual returned path before applying it.
    std::string sender = g_dbus_connection_get_unique_name(bus) + 1;
    std::replace(sender.begin(), sender.end(), '.', '_');
    handle = std::string(object) + "/request/" + sender + "/" + token;
    opening = true;
    subscription = g_dbus_connection_signal_subscribe(bus, owner.c_str(), request, "Response", nullptr,
        nullptr, G_DBUS_SIGNAL_FLAGS_NONE, response, this, nullptr);
    auto params = share ? g_variant_new("(s@a{sv})", parent.c_str(), g_variant_dict_end(&options))
                        : g_variant_new("(ss@a{sv})", parent.c_str(), "Save PNG", g_variant_dict_end(&options));
    call(share ? email : chooser, share ? "ComposeEmail" : "SaveFile", params,
         G_VARIANT_TYPE("(o)"), [this](GVariant* reply) {
           if (!reply) return finish(Result::Failed);
           const char* path;
           g_variant_get(reply, "(&o)", &path);
           opening = false;
           if (early && handle == path) return response(bus, nullptr, path, nullptr, nullptr, early, this);
           handle = path;
           g_clear_pointer(&early, g_variant_unref);
           deadline = g_get_monotonic_time() + 300 * G_TIME_SPAN_SECOND;
         }, fds);
  }

  void poll() override {
    ContextScope scope(context);
    if (bus && g_dbus_connection_is_closed(bus)) disconnect();
    while (g_main_context_iteration(context, false)) {}
    if (done && !opening && !handle.empty() && g_get_monotonic_time() >= deadline) interrupt();
  }
};
}
std::unique_ptr<DesktopExport> desktopExport(SDL_Window* window) {
  return std::make_unique<Portal>(window);
}
}
