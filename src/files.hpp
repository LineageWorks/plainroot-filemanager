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
  std::string original_path, deletion_date, info_path;
  // Trash entries retain the identities displayed when the restore choice was made.
  guint64 trash_device = 0, trash_inode = 0, info_inode = 0;
  gint64 info_timestamp = 0, info_nsec = 0;
  bool operator==(const Entry &) const = default;
};

bool list_directory(GFile *folder, GCancellable *cancel,
                    std::vector<Entry> &entries, GError **error, bool show_hidden = false);
bool list_trash(const std::vector<std::string> &mounts, GCancellable *cancel,
                std::vector<Entry> &entries, GError **error);
bool restore(const Entry &entry, GError **error);
bool valid_folder_name(const std::string &name);

struct FileTemplate {
  std::string path, label, sort_key;
  guint32 device;
  guint64 inode;
};
enum class TemplateCopy { Created, Unavailable, Exists, Failed };
std::vector<FileTemplate> list_templates(GCancellable *cancel);
TemplateCopy copy_template(const FileTemplate &source, GFile *target, GCancellable *cancel);

} // namespace files
