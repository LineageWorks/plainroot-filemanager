#include "files.hpp"

#include <glib/gstdio.h>
#include <cstdio>

int main() {
  g_autoptr(GError) error = nullptr;
  g_autofree char *path = g_dir_make_tmp("plainroot-filemanager-XXXXXX", &error);
  if (!path) return 1;
  g_autoptr(GFile) folder = g_file_new_for_path(path);
  g_autofree char *subdir = g_build_filename(path, "z", nullptr);
  g_autofree char *file = g_build_filename(path, "a", nullptr);
  g_autofree char *hidden = g_build_filename(path, ".hidden", nullptr);
  std::vector<files::Entry> entries;
  bool ok = g_mkdir(subdir, 0700) == 0 &&
            g_file_set_contents(file, "", 0, &error) &&
            g_file_set_contents(hidden, "", 0, &error) &&
            files::list_directory(folder, nullptr, entries, &error) &&
            entries.size() == 2 && entries[0].directory && entries[0].name == "z" &&
            !entries[1].directory && entries[1].name == "a" &&
            files::valid_folder_name("תיקייה") &&
            !files::valid_folder_name("") && !files::valid_folder_name(".") &&
            !files::valid_folder_name("..") && !files::valid_folder_name("a/b");
  entries.clear();
  ok = ok && files::list_directory(folder, nullptr, entries, &error, true) &&
       entries.size() == 3 && entries[0].directory &&
       entries[1].name == ".hidden" && entries[1].hidden &&
       entries[2].name == "a" && !entries[2].hidden;
  if (!ok) std::fprintf(stderr, "%s\n", error ? error->message : "Unexpected directory listing or folder name");
  g_remove(hidden);
  g_remove(file);
  g_rmdir(subdir);
  g_rmdir(path);
  return ok ? 0 : 1;
}
