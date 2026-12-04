#pragma once

#include <gio/gio.h>

#include <string>
#include <vector>

namespace files {

struct Entry {
  std::string name;
  std::string display_name;
  std::string sort_key;
  bool directory;
};

bool list_directory(GFile *folder, GCancellable *cancel,
                    std::vector<Entry> &entries, GError **error);
bool valid_folder_name(const std::string &name);

} // namespace files
