#include "files.hpp"

#include <plainroot/core/filesystem_atomic_writer.hpp>

#include <algorithm>
#include <array>
#include <filesystem>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

namespace files {

bool list_directory(GFile *folder, GCancellable *cancel,
                    std::vector<Entry> &entries, GError **error, bool show_hidden) {
  g_autoptr(GFileEnumerator) enumerator = g_file_enumerate_children(
      folder, "standard::name,standard::display-name,standard::is-hidden,standard::type,standard::size,standard::content-type,time::modified",
      G_FILE_QUERY_INFO_NONE, cancel, error);
  if (!enumerator)
    return false;
  while (true) {
    GFileInfo *info = nullptr;
    if (!g_file_enumerator_iterate(enumerator, &info, nullptr, cancel, error))
      return false;
    if (!info)
      break;
    if (!show_hidden && g_file_info_get_is_hidden(info))
      continue;
    const char *label = g_file_info_get_display_name(info);
    g_autofree char *key = g_utf8_collate_key_for_filename(label, -1);
    const char *content_type = g_file_info_get_content_type(info);
    g_autoptr(GDateTime) modified = g_file_info_get_modification_date_time(info);
    entries.push_back({g_file_info_get_name(info), label, key,
                       g_file_info_get_file_type(info) == G_FILE_TYPE_DIRECTORY,
                       bool(g_file_info_get_is_hidden(info)), g_file_info_get_size(info),
                       modified ? g_date_time_to_unix(modified) : -1,
                       content_type ? content_type : "", {}, {}, {}});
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

namespace fs = std::filesystem;

static bool private_directory(const fs::path &path) {
  struct stat st{};
  return lstat(path.c_str(), &st) == 0 && S_ISDIR(st.st_mode) && st.st_uid == getuid()
         && !(st.st_mode & 0077);
}

bool list_trash(const std::vector<std::string> &mounts, GCancellable *cancel,
                std::vector<Entry> &entries, GError **error) {
  using Bin = std::pair<fs::path, fs::path>;
  std::vector<Bin> roots{{fs::path(g_get_user_data_dir()) / "Trash", {}}};
  const std::string uid = std::to_string(getuid());
  for (const auto &mount : mounts) {
    fs::path top(mount);
    struct stat st{};
    if (lstat((top / ".Trash").c_str(), &st) == 0 && S_ISDIR(st.st_mode) && (st.st_mode & S_ISVTX))
      roots.emplace_back(top / ".Trash" / uid, top);
    roots.emplace_back(top / (".Trash-" + uid), top);
  }
  for (const auto &[root, top] : roots) {
    if (!private_directory(root)) continue;
    struct stat st{};
    if (lstat((root / "files").c_str(), &st) || !S_ISDIR(st.st_mode) ||
        lstat((root / "info").c_str(), &st) || !S_ISDIR(st.st_mode)) continue;
    g_autoptr(GFile) folder = g_file_new_for_path((root / "files").c_str());
    std::vector<Entry> bin;
    if (!list_directory(folder, cancel, bin, error, true)) return false;
    for (auto &entry : bin) {
      if (g_cancellable_set_error_if_cancelled(cancel, error)) return false;
      auto info = root / "info" / (entry.name + ".trashinfo");
      if (lstat(info.c_str(), &st) || !S_ISREG(st.st_mode) || st.st_size > 65536) continue;
      g_autoptr(GKeyFile) key = g_key_file_new();
      if (!g_key_file_load_from_file(key, info.c_str(), G_KEY_FILE_NONE, nullptr)) continue;
      g_autofree char *encoded = g_key_file_get_value(key, "Trash Info", "Path", nullptr);
      g_autofree char *decoded = encoded ? g_uri_unescape_string(encoded, nullptr) : nullptr;
      g_autofree char *date = g_key_file_get_value(key, "Trash Info", "DeletionDate", nullptr);
      if (!decoded || !*decoded || !date || !g_utf8_validate(date, -1, nullptr)) continue;
      fs::path original(decoded);
      if (original.filename().empty() || original.filename() == "." ||
          std::find(original.begin(), original.end(), "..") != original.end()) continue;
      if (original.is_relative()) {
        if (top.empty()) continue;
        original = top / original;
      }
      entry.original_path = original;
      entry.deletion_date = date;
      entry.info_path = info;
      entry.name = root / "files" / entry.name;
      entry.info_inode = st.st_ino;
      entry.info_timestamp = st.st_ctim.tv_sec;
      entry.info_nsec = st.st_ctim.tv_nsec;
      struct stat item{};
      if (lstat(entry.name.c_str(), &item) || item.st_dev != st.st_dev) continue;
      entry.trash_device = item.st_dev;
      entry.trash_inode = item.st_ino;
      g_autofree char *display = g_filename_display_name(original.filename().c_str());
      entry.display_name = display;
      entries.push_back(std::move(entry));
    }
  }
  std::sort(entries.begin(), entries.end(), [](const auto &a, const auto &b) {
    return a.deletion_date != b.deletion_date ? a.deletion_date > b.deletion_date : a.name < b.name;
  });
  return true;
}

bool restore(const Entry &entry, GError **error) {
  struct stat item{}, info{};
  if (entry.original_path.empty() || entry.info_path.empty() ||
      lstat(entry.name.c_str(), &item) || lstat(entry.info_path.c_str(), &info) ||
      item.st_dev != entry.trash_device || item.st_ino != entry.trash_inode ||
      info.st_dev != entry.trash_device || info.st_ino != entry.info_inode ||
      info.st_ctim.tv_sec != entry.info_timestamp || info.st_ctim.tv_nsec != entry.info_nsec) {
    g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_FAILED, g_strerror(ESTALE));
    return false;
  }
  if (renameat2(AT_FDCWD, entry.name.c_str(), AT_FDCWD, entry.original_path.c_str(), RENAME_NOREPLACE) ||
      unlink(entry.info_path.c_str())) {
    g_set_error_literal(error, G_IO_ERROR, g_io_error_from_errno(errno), g_strerror(errno));
    return false;
  }
  return true;
}

bool valid_folder_name(const std::string &name) {
  return !name.empty() && name != "." && name != ".." &&
         name.find('/') == std::string::npos && name.find('\0') == std::string::npos;
}

std::vector<FileTemplate> list_templates(GCancellable *cancel) {
  const auto *configured = g_get_user_special_dir(G_USER_DIRECTORY_TEMPLATES);
  if (!configured || !g_path_is_absolute(configured)) return {};
  std::error_code error;
  const auto directory = fs::canonical(configured, error);
  if (error) return {};
  const auto home = fs::canonical(g_get_home_dir(), error);
  if (error || directory == home) return {};

  g_autoptr(GFile) folder = g_file_new_for_path(directory.c_str());
  g_autoptr(GFileEnumerator) children = g_file_enumerate_children(folder,
      "standard::name,standard::display-name,standard::type,standard::is-hidden,access::can-read,unix::device,unix::inode",
      G_FILE_QUERY_INFO_NOFOLLOW_SYMLINKS, cancel, nullptr);
  if (!children) return {};
  std::vector<FileTemplate> templates;
  for (;;) {
    GFileInfo *info = nullptr;
    if (!g_file_enumerator_iterate(children, &info, nullptr, cancel, nullptr)) return {};
    if (!info) break;
    if (g_file_info_get_file_type(info) != G_FILE_TYPE_REGULAR || g_file_info_get_is_hidden(info) ||
        !g_file_info_get_attribute_boolean(info, G_FILE_ATTRIBUTE_ACCESS_CAN_READ)) continue;
    const auto *name = g_file_info_get_name(info);
    const auto *label = g_file_info_get_display_name(info);
    if (!name || !label || !valid_folder_name(name)) continue;
    g_autofree char *key = g_utf8_collate_key_for_filename(label, -1);
    templates.push_back({(directory / name).string(), label, key,
        g_file_info_get_attribute_uint32(info, G_FILE_ATTRIBUTE_UNIX_DEVICE),
        g_file_info_get_attribute_uint64(info, G_FILE_ATTRIBUTE_UNIX_INODE)});
  }
  std::ranges::sort(templates, [](const FileTemplate &left, const FileTemplate &right) {
    return left.sort_key == right.sort_key ? left.path < right.path : left.sort_key < right.sort_key;
  });
  return templates;
}

TemplateCopy copy_template(const FileTemplate &source, GFile *target, GCancellable *cancel) {
  g_autofree char *path = g_file_get_path(target);
  if (!path || g_cancellable_is_cancelled(cancel)) return TemplateCopy::Failed;
  const struct FileDescriptor {
    int fd;
    ~FileDescriptor() { if (fd >= 0) close(fd); }
  } input{open(source.path.c_str(), O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK)};
  struct stat status{};
  if (input.fd < 0 || fstat(input.fd, &status) != 0 || !S_ISREG(status.st_mode) ||
      status.st_dev != source.device || status.st_ino != source.inode) return TemplateCopy::Unavailable;

  namespace core = plainroot::core::filesystem;
  core::AtomicWriter writer;
  core::WriteOptions options;
  options.flags = PLAINROOT_CORE_FS_WRITE_NO_REPLACE;
  auto result = writer.open(path, options);
  if (result == PLAINROOT_CORE_FS_ALREADY_EXISTS) return TemplateCopy::Exists;
  if (result != PLAINROOT_CORE_FS_OK) return TemplateCopy::Failed;
  std::array<std::byte, 65536> buffer;
  while (!g_cancellable_is_cancelled(cancel)) {
    const auto bytes = read(input.fd, buffer.data(), buffer.size());
    if (bytes < 0 && errno == EINTR) continue;
    if (bytes < 0) return TemplateCopy::Failed;
    if (bytes == 0) break;
    if (writer.write(std::span(buffer).first(static_cast<size_t>(bytes))) != PLAINROOT_CORE_FS_OK)
      return TemplateCopy::Failed;
  }
  if (g_cancellable_is_cancelled(cancel)) return TemplateCopy::Failed;
  result = writer.commit();
  if (result == PLAINROOT_CORE_FS_ALREADY_EXISTS) return TemplateCopy::Exists;
  return result == PLAINROOT_CORE_FS_OK ? TemplateCopy::Created : TemplateCopy::Failed;
}

} // namespace files
