#include "files.hpp"

#include <algorithm>

namespace files {

bool list_directory(GFile *folder, GCancellable *cancel,
                    std::vector<Entry> &entries, GError **error) {
  g_autoptr(GFileEnumerator) enumerator = g_file_enumerate_children(
      folder, "standard::name,standard::display-name,standard::is-hidden,standard::type",
      G_FILE_QUERY_INFO_NONE, cancel, error);
  if (!enumerator)
    return false;
  while (true) {
    GFileInfo *info = nullptr;
    if (!g_file_enumerator_iterate(enumerator, &info, nullptr, cancel, error))
      return false;
    if (!info)
      break;
    if (g_file_info_get_is_hidden(info))
      continue;
    const char *label = g_file_info_get_display_name(info);
    g_autofree char *key = g_utf8_collate_key_for_filename(label, -1);
    entries.push_back({g_file_info_get_name(info), label, key,
                       g_file_info_get_file_type(info) == G_FILE_TYPE_DIRECTORY});
  }
  std::sort(entries.begin(), entries.end(), [](const Entry &a, const Entry &b) {
    if (a.directory != b.directory)
      return a.directory;
    if (a.sort_key != b.sort_key)
      return a.sort_key < b.sort_key;
    return a.name < b.name;
  });
  return true;
}

bool valid_folder_name(const std::string &name) {
  return !name.empty() && name != "." && name != ".." &&
         name.find('/') == std::string::npos && name.find('\0') == std::string::npos;
}

} // namespace files
