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
  bool hidden;
  goffset size;
  gint64 modified;
  std::string content_type;
};

bool list_directory(GFile *folder, GCancellable *cancel,
                    std::vector<Entry> &entries, GError **error, bool show_hidden = false);
bool valid_folder_name(const std::string &name);

} // namespace files
