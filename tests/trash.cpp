#include "files.hpp"
#include <glib/gstdio.h>
#include <cassert>
#include <filesystem>
#include <fstream>
#include <unistd.h>

int main() {
  namespace fs = std::filesystem;
  g_autofree char *tmp = g_dir_make_tmp("plainroot-restore-XXXXXX", nullptr);
  assert(tmp);
  fs::path root(tmp);
  g_setenv("HOME", tmp, true);
  g_setenv("XDG_DATA_HOME", tmp, true);
  auto mount = root/"disk";
  auto home = root/"Trash";
  auto volume = mount/(".Trash-" + std::to_string(getuid()));
  for (auto &bin : {home, volume}) {
    assert(!g_mkdir_with_parents((bin/"files").c_str(), 0700));
    assert(!g_mkdir((bin/"info").c_str(), 0700));
    std::ofstream(bin/"files/item.1") << "trashed";
    g_autofree char *encoded = g_uri_escape_string((bin == home ? root/"a b" : fs::path("a b")).c_str(), "/", false);
    std::ofstream(bin/"info/item.1.trashinfo") << "[Trash Info]\nPath=" << encoded << "\nDeletionDate=2026-12-04T12:00:00\n";
  }
  std::vector<files::Entry> entries;
  g_autoptr(GError) error = nullptr;
  assert(files::list_trash({mount}, nullptr, entries, &error) && entries.size() == 2);
  for (auto &entry : entries) {
    assert(entry.display_name == "a b" && entry.deletion_date == "2026-12-04T12:00:00");
    std::ofstream(entry.original_path) << "existing";
    assert(!files::restore(entry, &error));
    assert(g_error_matches(error, G_IO_ERROR, G_IO_ERROR_EXISTS));
    g_clear_error(&error);
    std::string value;
    std::ifstream(entry.original_path) >> value;
    assert(value == "existing" && fs::exists(entry.info_path));
    fs::remove(entry.original_path);
    assert(files::restore(entry, &error));
    std::ifstream(entry.original_path) >> value;
    assert(value == "trashed" && !fs::exists(entry.info_path));
  }
  // Import the metadata written by a separate GIO client in this private home.
  auto external = root/"from GIO";
  std::ofstream(external) << "external";
  gchar *command[] = {const_cast<char *>("gio"), const_cast<char *>("trash"),
                      const_cast<char *>(external.c_str()), nullptr};
  gint status = 0;
  assert(g_spawn_sync(nullptr, command, nullptr, G_SPAWN_SEARCH_PATH, nullptr, nullptr,
                      nullptr, nullptr, &status, &error));
  assert(g_spawn_check_wait_status(status, &error));
  entries.clear();
  assert(files::list_trash({}, nullptr, entries, &error) && entries.size() == 1);
  assert(entries[0].original_path == external && files::restore(entries[0], &error));
  assert(fs::exists(external));
  fs::remove_all(root);
}
