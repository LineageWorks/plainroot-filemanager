#include "files.hpp"

#include <filesystem>
#include <fstream>
#include <iterator>
#include <string_view>
#include <sys/stat.h>

namespace fs = std::filesystem;

std::string read_file(const fs::path &path) {
  std::ifstream file(path, std::ios::binary);
  return {std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
}

int main(int argc, char **argv) {
  g_assert_cmpint(argc, ==, 2);
  const std::string_view mode(argv[1]);
  g_autofree char *temporary = g_dir_make_tmp("plainroot-templates-XXXXXX", nullptr);
  g_assert_nonnull(temporary);
  const struct Scope {
    fs::path path;
    ~Scope() { std::error_code error; fs::remove_all(path, error); }
  } root{temporary};
  const auto home = root.path / "home";
  const auto config = root.path / "config";
  auto templates = home / "Vorlagen für mich";
  std::string setting = "$HOME/Vorlagen für mich";
  if (mode == "absolute") {
    templates = root.path / "absolute Templates";
    setting = templates;
  } else if (mode == "disabled") {
    setting = "$HOME/";
  } else if (mode == "missing") {
    setting = "$HOME/missing";
  }
  fs::create_directories(home);
  fs::create_directories(templates / "directory");
  fs::create_directories(config);
  const auto destination = root.path / "destination";
  fs::create_directory(destination);
  g_setenv("HOME", home.c_str(), true);
  g_setenv("XDG_CONFIG_HOME", config.c_str(), true);
  std::ofstream(config / "user-dirs.dirs") << "XDG_TEMPLATES_DIR=\"" << setting << "\"\n";
  const std::string payload("שלום\r\n\x00\xff", 12);
  std::ofstream(templates / "Résumé.txt", std::ios::binary).write(payload.data(), payload.size());
  std::ofstream(home / "home.txt") << "home";
  std::ofstream(templates / ".hidden") << "hidden";
  fs::create_symlink(home / "home.txt", templates / "link");
  g_assert_cmpint(mkfifo((templates / "pipe").c_str(), 0600), ==, 0);

  const auto found = files::list_templates(nullptr);
  if (mode == "disabled" || mode == "missing") {
    g_assert_true(found.empty());
    return 0;
  }
  g_assert_cmpuint(found.size(), ==, 1);
  g_assert_cmpstr(found.front().label.c_str(), ==, "Résumé.txt");
  const auto copy = destination / "New document.txt";
  g_autoptr(GFile) target = g_file_new_for_path(copy.c_str());
  g_assert_true(files::copy_template(found.front(), target, nullptr) == files::TemplateCopy::Created);
  g_assert_true(read_file(copy) == payload);
  std::ofstream(copy) << "existing";
  g_assert_true(files::copy_template(found.front(), target, nullptr) == files::TemplateCopy::Exists);
  g_assert_true(read_file(copy) == "existing");
  g_assert_true(read_file(templates / "Résumé.txt") == payload);

  const auto cancelled = destination / "cancelled";
  g_autoptr(GFile) cancelled_file = g_file_new_for_path(cancelled.c_str());
  g_autoptr(GCancellable) token = g_cancellable_new();
  g_cancellable_cancel(token);
  g_assert_true(files::copy_template(found.front(), cancelled_file, token) == files::TemplateCopy::Failed);
  g_assert_false(fs::exists(cancelled));
  fs::remove(templates / "Résumé.txt");
  fs::create_symlink(home / "home.txt", templates / "Résumé.txt");
  g_assert_true(files::copy_template(found.front(), cancelled_file, nullptr) == files::TemplateCopy::Unavailable);
  g_assert_false(fs::exists(cancelled));
  return 0;
}
