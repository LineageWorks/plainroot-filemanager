#include <gio/gio.h>

#include <cstring>
#include <map>
#include <string>
#include <vector>

namespace {
constexpr char browser_xml[] = R"(<node><interface name="org.freedesktop.FileManager1">
<method name="ShowFolders"><arg type="as" direction="in"/><arg type="s" direction="in"/></method>
<method name="ShowItems"><arg type="as" direction="in"/><arg type="s" direction="in"/></method>
<method name="ShowItemProperties"><arg type="as" direction="in"/><arg type="s" direction="in"/></method>
</interface></node>)";
constexpr char app_xml[] = R"(<node><interface name="org.freedesktop.Application">
<method name="Activate"><arg type="a{sv}" direction="in"/></method>
<method name="Open"><arg type="as" direction="in"/><arg type="a{sv}" direction="in"/></method>
<method name="ActivateAction"><arg type="s" direction="in"/><arg type="av" direction="in"/><arg type="a{sv}" direction="in"/></method>
</interface></node>)";

struct Service {
  std::string binary;
  GMainLoop *loop;
  guint idle = 0;

  void reset_timeout() {
    if (idle) g_source_remove(idle);
    idle = g_timeout_add_seconds(30, [](gpointer p) -> gboolean {
      g_main_loop_quit(static_cast<Service *>(p)->loop);
      return G_SOURCE_REMOVE;
    }, this);
  }
};

bool launch(Service &service, const char *method, GVariant *uris, const char *token, GError **error) {
  const bool properties = !strcmp(method, "ShowItemProperties");
  const bool reveal = !strcmp(method, "ShowItems");
  std::vector<std::vector<std::string>> windows;
  std::map<std::string, size_t> parents;
  const auto count = uris ? g_variant_n_children(uris) : 0;
  if (count > 256) {
    g_set_error_literal(error, G_DBUS_ERROR, G_DBUS_ERROR_LIMITS_EXCEEDED, "Too many URIs");
    return false;
  }
  for (gsize n = 0; n < count; ++n) {
    const char *uri;
    g_variant_get_child(uris, n, "&s", &uri);
    g_autofree char *host = nullptr;
    g_autofree char *path = g_filename_from_uri(uri, &host, error);
    if (!path) return false;
    if (host && *host && g_ascii_strcasecmp(host, "localhost") && g_ascii_strcasecmp(host, g_get_host_name())) {
      g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_NOT_SUPPORTED, "Remote host is unsupported");
      return false;
    }
    if (properties) windows.push_back({service.binary, "--properties", path});
    else if (reveal) {
      g_autofree char *parent = g_path_get_dirname(path);
      auto [it, added] = parents.emplace(parent, windows.size());
      if (added) windows.push_back({service.binary, "--reveal", parent});
      g_autofree char *base = g_path_get_basename(path);
      windows[it->second].emplace_back(base);
    } else windows.push_back({service.binary, path});
  }
  if (!strcmp(method, "Activate")) windows.push_back({service.binary});
  g_autoptr(GSubprocessLauncher) launcher = g_subprocess_launcher_new(G_SUBPROCESS_FLAGS_NONE);
  g_subprocess_launcher_unsetenv(launcher, "DESKTOP_STARTUP_ID");
  g_subprocess_launcher_unsetenv(launcher, "XDG_ACTIVATION_TOKEN");
  if (token && *token) g_subprocess_launcher_setenv(launcher, "XDG_ACTIVATION_TOKEN", token, true);
  for (auto &window : windows) {
    std::vector<const char *> argv;
    for (auto &arg : window) argv.push_back(arg.c_str());
    argv.push_back(nullptr);
    g_autoptr(GSubprocess) child = g_subprocess_launcher_spawnv(launcher, argv.data(), error);
    if (!child) return false;
    g_subprocess_launcher_unsetenv(launcher, "XDG_ACTIVATION_TOKEN");
  }
  return true;
}

void call(GDBusConnection *, const char *, const char *, const char *interface, const char *method,
          GVariant *args, GDBusMethodInvocation *request, gpointer data) {
  auto &service = *static_cast<Service *>(data);
  service.reset_timeout();
  if (!strcmp(method, "ActivateAction")) {
    g_dbus_method_invocation_return_error_literal(request, G_DBUS_ERROR, G_DBUS_ERROR_INVALID_ARGS,
                                                   "No desktop actions are declared");
    return;
  }
  const bool activate = !strcmp(method, "Activate");
  g_autoptr(GVariant) uris = activate ? nullptr : g_variant_get_child_value(args, 0);
  g_autoptr(GVariant) platform = g_variant_get_child_value(args, activate ? 0 : 1);
  const char *token = nullptr;
  if (!strcmp(interface, "org.freedesktop.Application")) {
    if (!g_variant_lookup(platform, "activation-token", "&s", &token))
      g_variant_lookup(platform, "desktop-startup-id", "&s", &token);
  } else token = g_variant_get_string(platform, nullptr);
  g_autoptr(GError) error = nullptr;
  if (launch(service, method, uris, token, &error)) g_dbus_method_invocation_return_value(request, nullptr);
  else g_dbus_method_invocation_return_gerror(request, error);
}
}

int main() {
  g_autoptr(GError) error = nullptr;
  g_autoptr(GDBusConnection) bus = g_bus_get_sync(G_BUS_TYPE_SESSION, nullptr, &error);
  g_autofree char *exe = g_file_read_link("/proc/self/exe", nullptr);
  if (!bus || !exe) return 1;
  g_autofree char *dir = g_path_get_dirname(exe);
  g_autoptr(GMainLoop) loop = g_main_loop_new(nullptr, false);
  Service service{std::string(dir) + "/plainroot-filemanager", loop};
  static const GDBusInterfaceVTable vtable{call, nullptr, nullptr, {}};
  const char *names[] = {"org.plainroot.FileManager", "org.freedesktop.FileManager1"};
  const char *paths[] = {"/org/plainroot/FileManager", "/org/freedesktop/FileManager1"};
  const char *xml[] = {app_xml, browser_xml};
  for (unsigned i = 0; i < 2; ++i) {
    g_autoptr(GDBusNodeInfo) info = g_dbus_node_info_new_for_xml(xml[i], nullptr);
    if (!g_dbus_connection_register_object(bus, paths[i], info->interfaces[0], &vtable, &service, nullptr, &error))
      return 1;
    g_autoptr(GVariant) reply = g_dbus_connection_call_sync(bus, "org.freedesktop.DBus",
        "/org/freedesktop/DBus", "org.freedesktop.DBus", "RequestName", g_variant_new("(su)", names[i], 4u),
        G_VARIANT_TYPE("(u)"), G_DBUS_CALL_FLAGS_NONE, 3000, nullptr, &error);
    if (!reply) return 1;
    guint32 result;
    g_variant_get(reply, "(u)", &result);
    if (i == 0 && result != 1) return 0;
  }
  service.reset_timeout();
  g_main_loop_run(loop);
}
