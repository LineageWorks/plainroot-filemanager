#define main filemanager_main
#include "../src/main.cpp"
#undef main
#include <plainroot/ui/accessibility.h>

#include <glib/gstdio.h>

#include <cassert>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <thread>

static void test_places_config(std::string_view mode) {
  namespace fs = std::filesystem;
  g_autofree char *temporary = g_dir_make_tmp("plainroot-manager-places-XXXXXX", nullptr);
  assert(temporary);
  const fs::path root(temporary);
  const auto home = root / "home";
  const auto relative = root / "launch-config";
  const auto custom = root / "custom-config";
  for (const auto &base : {home / ".config", custom, relative}) {
    const auto folder = home / base.filename() / "Verträge und Dokumente";
    fs::create_directories(folder);
    fs::create_directories(base / "gtk-3.0");
    std::ofstream user_dirs(base / "user-dirs.dirs");
    user_dirs << "XDG_DOCUMENTS_DIR=\"" << folder.string() << "\"\n";
    assert(user_dirs);
    g_autofree char *uri = g_filename_to_uri(folder.c_str(), nullptr, nullptr);
    std::ofstream bookmarks(base / "gtk-3.0" / "bookmarks");
    assert(uri);
    bookmarks << uri << " Saved Documents\n";
    assert(bookmarks);
  }

  const auto original_directory = fs::current_path();
  fs::current_path(root);
  assert(g_setenv("HOME", home.c_str(), TRUE));
  const auto expected_config = mode == "absolute" ? custom : home / ".config";
  if (mode == "unset") {
    g_unsetenv("XDG_CONFIG_HOME");
  } else {
    const auto setting = mode == "relative" ? relative.filename() :
                         mode == "absolute" ? custom : fs::path{};
    assert(g_setenv("XDG_CONFIG_HOME", setting.c_str(), TRUE));
  }
  char executable[] = "plainroot-filemanager";
  char help[] = "--help";
  char *arguments[] = {executable, help, nullptr};
  assert(filemanager_main(2, arguments) == 0);
  const auto expected = home / expected_config.filename() / "Verträge und Dokumente";
  assert(expected_config == fs::path(g_get_user_config_dir()));
  const char *documents = g_get_user_special_dir(G_USER_DIRECTORY_DOCUMENTS);
  assert(documents && expected == fs::path(documents));
  std::vector<std::string> bookmarks;
  assert(plainroot_toolkit_visit_gtk_bookmarks_v1(
      [](void *data, const char *, const char *, const char *native_path) {
        assert(native_path);
        static_cast<std::vector<std::string> *>(data)->emplace_back(native_path);
      }, &bookmarks));
  assert(bookmarks == std::vector<std::string>{expected.string()});
  fs::current_path(original_directory);
  fs::remove_all(root);
}

int main(int argc, char **argv) {
  if (argc == 2) {
    test_places_config(argv[1]);
    return 0;
  }
  g_autofree char *config = g_dir_make_tmp("plainroot-manager-config-XXXXXX", nullptr);
  assert(config && g_setenv("XDG_CONFIG_HOME", config, TRUE));
  assert(display_size(25) == "25 B");
  assert(display_size(1536) == "1.5 KiB");
  char error[512]{};
  plainroot_i18n_options_v1 locale{};
  locale.struct_size = sizeof(locale);
  locale.fallback_language_tag = "en";
  assert(plainroot_i18n_initialize_v1(&locale, error, sizeof(error)) == PLAINROOT_I18N_RESULT_OK);
  assert(plainroot_i18n_bind_domain_v1("plainroot-filemanager", nullptr, error, sizeof(error)) == PLAINROOT_I18N_RESULT_OK);
  plainroot_toolkit_font_resolver_options_v1 font_options{};
  font_options.struct_size = sizeof(font_options);
  font_options.language = "en";
  auto *fonts = plainroot_toolkit_font_set_create_v1(&font_options);
  plainroot_ui_context_options_v5 ui{};
  ui.struct_size = sizeof(ui);
  ui.base.struct_size = sizeof(ui.base);
  ui.base.base.struct_size = sizeof(ui.base.base);
  ui.base.base.base.struct_size = sizeof(ui.base.base.base);
  ui.base.base.base.base.struct_size = sizeof(ui.base.base.base.base);
  ui.base.base.base.base.language = "en";
  ui.base.base.base.base.text_direction = PLAINROOT_UI_TEXT_LTR;
  auto *context = plainroot_toolkit_ui_context_create_with_fonts_v1(fonts, &ui);
  plainroot_toolkit_font_set_destroy(fonts);
  assert(context);
  g_autofree char *directory = g_dir_make_tmp("plainroot-manager-test-XXXXXX", nullptr);
  assert(directory);
  g_autofree char *child_path = g_build_filename(directory, "child", nullptr);
  assert(g_mkdir_with_parents(child_path, 0700) == 0);
  g_autofree char *gtk_config = g_build_filename(config, "gtk-3.0", nullptr);
  g_autofree char *bookmark_file = g_build_filename(gtk_config, "bookmarks", nullptr);
  g_autofree char *child_uri = g_filename_to_uri(child_path, nullptr, nullptr);
  assert(child_uri && g_mkdir(gtk_config, 0700) == 0);
  const std::string bookmarks = std::string(child_uri) + " First label\n" +
      child_uri + " Duplicate\nsftp://example.invalid/project Remote\n";
  assert(g_file_set_contents(bookmark_file, bookmarks.c_str(), bookmarks.size(), nullptr));
  g_autofree char *hidden_path = g_build_filename(directory, ".hidden", nullptr);
  assert(g_file_set_contents(hidden_path, "example", -1, nullptr));
  auto browser = std::make_shared<Browser>();
  browser->context = context;
  assert(browser->create());
  assert(browser->bookmark_places.size() == 1);
  g_autoptr(GFile) bookmarked = g_file_new_for_path(child_path);
  assert(g_file_equal(bookmarked, browser->bookmark_places.front()->target.file));
  assert(g_remove(bookmark_file) == 0);
  browser->load_bookmarks();
  assert(browser->bookmark_places.empty());
  g_autoptr(GFile) root = g_file_new_for_path(directory);
  browser->visit(root);
  for (int i = 0; i < 500 && browser->rows.empty(); ++i) {
    while (g_main_context_iteration(nullptr, false)) {}
    std::this_thread::sleep_for(std::chrono::milliseconds(2));
  }
  assert(browser->rows.size() == 1);
  plainroot_ui_rect_v1 bounds{sizeof(bounds), 0, 0, 1200, 720};
  assert(plainroot_ui_context_layout_v1(context, &bounds) == PLAINROOT_UI_RESULT_OK);
  assert(plainroot_ui_widget_accessibility_perform_action_v1(browser->hidden_button,
      PLAINROOT_UI_ACCESSIBILITY_ACTION_DEFAULT) == PLAINROOT_UI_RESULT_OK);
  for (int i = 0; i < 500 && browser->rows.size() != 2; ++i) {
    while (g_main_context_iteration(nullptr, false)) {}
    std::this_thread::sleep_for(std::chrono::milliseconds(2));
  }
  assert(browser->show_hidden && g_file_equal(browser->folder, root));
  assert(browser->rows.size() == 2 && browser->rows[1].entry.name == ".hidden");
  assert(browser->rows[1].entry.size == 7 && browser->rows[1].entry.modified >= 0);
  // A context request on an unselected row selects it and opens its menu.
  const auto right_click = [&](Widget *widget) {
    plainroot_ui_rect_v1 rect{sizeof(rect), 0, 0, 0, 0};
    assert(plainroot_ui_context_layout_v1(context, &bounds) == PLAINROOT_UI_RESULT_OK);
    assert(plainroot_ui_widget_visual_bounds_v1(widget, &rect) == PLAINROOT_UI_RESULT_OK);
    assert(plainroot_ui_context_request_context_menu_v1(
        context, 0, rect.x + rect.width / 2, rect.y + rect.height / 2));
  };
  const auto menu_visible = [&] {
    const Widget *menu = nullptr;
    return plainroot_ui_context_accessible_surface_v1(context, 1, &menu) == PLAINROOT_UI_RESULT_OK && menu != nullptr;
  };
  right_click(browser->rows[1].control);
  assert(menu_visible());
  plainroot_toolkit_file_actions_close_v1(browser->actions);

  uint8_t visible = 0;
  assert(plainroot_ui_widget_get_visible_v1(browser->preview_panel, &visible) == PLAINROOT_UI_RESULT_OK && visible);
  assert(browser->selected && browser->selected->entry.name == ".hidden");
  assert(plainroot_ui_context_layout_v1(context, &bounds) == PLAINROOT_UI_RESULT_OK);
  assert(plainroot_ui_widget_accessibility_perform_action_v1(browser->hidden_button,
      PLAINROOT_UI_ACCESSIBILITY_ACTION_DEFAULT) == PLAINROOT_UI_RESULT_OK);
  for (int i = 0; i < 500 && browser->rows.size() != 1; ++i) {
    while (g_main_context_iteration(nullptr, false)) {}
    std::this_thread::sleep_for(std::chrono::milliseconds(2));
  }
  assert(!browser->show_hidden && g_file_equal(browser->folder, root));
  assert(!browser->selected);
  assert(browser->rows.size() == 1);
  assert(plainroot_ui_context_layout_v1(context, &bounds) == PLAINROOT_UI_RESULT_OK);
  browser->select(browser->rows.front());
  assert(browser->selected && browser->selected->entry.name == "child");
  auto wait_until = [&](auto predicate) {
    for (int i = 0; i < 1000 && !predicate(); ++i) {
      while (g_main_context_iteration(nullptr, false)) {}
      std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    return predicate();
  };
  g_autofree char *external = g_build_filename(directory, "download.part", nullptr);
  g_autofree char *renamed = g_build_filename(directory, "download", nullptr);
  assert(g_file_set_contents(external, "abc", -1, nullptr));
  assert(wait_until([&] { return browser->rows.size() == 2; }));
  assert(browser->selected && browser->selected->entry.name == "child");
  assert(g_rename(external, renamed) == 0);
  assert(wait_until([&] { return browser->rows.back().entry.name == "download"; }));
  browser->select(browser->rows.back());
  assert(g_file_set_contents(renamed, "longer", -1, nullptr));
  assert(wait_until([&] { return browser->selected && browser->selected->entry.size == 6; }));
  assert(g_remove(renamed) == 0);
  assert(wait_until([&] { return browser->rows.size() == 1 && !browser->selected; }));
  browser->select(browser->rows.front());
  for (bool grid : {true, false}) {
    assert(plainroot_ui_widget_accessibility_perform_action_v1(
        grid ? browser->grid_button : browser->list_button,
        PLAINROOT_UI_ACCESSIBILITY_ACTION_DEFAULT) == PLAINROOT_UI_RESULT_OK);
    size_t count = 0;
    assert(plainroot_ui_widget_accessibility_child_count_v1(browser->scroll, &count) == PLAINROOT_UI_RESULT_OK && count == 1);
    assert(plainroot_ui_context_layout_v1(context, &bounds) == PLAINROOT_UI_RESULT_OK);
    assert(browser->grid == grid);
    assert(browser->selected && browser->selected->entry.name == "child");
    plainroot_ui_accessibility_info_v1 info{};
    info.struct_size = sizeof(info);
    assert(plainroot_ui_widget_accessibility_v1(browser->selected->control, &info) == PLAINROOT_UI_RESULT_OK);
    assert(info.state & PLAINROOT_UI_WIDGET_STATE_CHECKED);
    assert(!menu_visible());
    auto *target = browser->selected->control;
    assert(plainroot_ui_widget_accessibility_perform_action_v1(
        target, PLAINROOT_UI_ACCESSIBILITY_ACTION_DEFAULT) == PLAINROOT_UI_RESULT_OK);
    assert(!menu_visible());
    assert(plainroot_ui_widget_accessibility_perform_action_v1(
        target, PLAINROOT_UI_ACCESSIBILITY_ACTION_FOCUS) == PLAINROOT_UI_RESULT_OK);
    assert(plainroot_ui_context_request_context_menu_v1(context, 1, 0, 0));
    assert(menu_visible());
    plainroot_toolkit_file_actions_close_v1(browser->actions);
  }
  // A mounted drive appears in Places and can be opened from the compact menu.
  browser->update_drives({child_path});
  assert(browser->drive_places.size() == 1);
  plainroot_ui_menu_set_open_v1(browser->places_menu, 1);
  assert(plainroot_ui_widget_accessibility_perform_action_v1(browser->drive_places.front()->menu,
      PLAINROOT_UI_ACCESSIBILITY_ACTION_DEFAULT) == PLAINROOT_UI_RESULT_OK);
  browser->update_drives({});
  assert(browser->drive_places.empty());
  // Navigate history, then rename and move two files.
  browser->travel(-1);
  assert(g_file_equal(browser->folder, root));
  browser->travel(1);
  browser->travel(-1);
  assert(wait_until([&] { return !browser->pending && browser->rows.size() == 1; }));
  g_autofree char *source = g_build_filename(directory, "source.txt", nullptr);
  g_autofree char *other = g_build_filename(directory, "other.txt", nullptr);
  assert(g_file_set_contents(source, "first", -1, nullptr) && g_file_set_contents(other, "second", -1, nullptr));
  assert(wait_until([&] { return browser->rows.size() == 3; }));
  const auto key = [&](uint32_t key_code, uint32_t mods = 0) {
    assert(plainroot_ui_context_layout_v1(context, &bounds) == PLAINROOT_UI_RESULT_OK);
    plainroot_ui_event_v1 event{};
    event.struct_size = sizeof(event);
    event.type = PLAINROOT_UI_EVENT_KEY_DOWN;
    event.key = key_code;
    event.modifiers = mods;
    assert(plainroot_ui_context_handle_event_v1(context, &event) == PLAINROOT_UI_RESULT_OK);
  };
  const auto click = [&](size_t index, uint32_t mods) {
    assert(plainroot_ui_context_layout_v1(context, &bounds) == PLAINROOT_UI_RESULT_OK);
    plainroot_ui_rect_v1 rect{sizeof(rect), 0, 0, 0, 0};
    assert(plainroot_ui_widget_visual_bounds_v1(browser->rows[index].control, &rect) == PLAINROOT_UI_RESULT_OK);
    plainroot_ui_event_v1 event{};
    event.struct_size = sizeof(event);
    event.type = PLAINROOT_UI_EVENT_POINTER_DOWN;
    event.modifiers = mods;
    event.x = rect.x + rect.width / 2;
    event.y = rect.y + rect.height / 2;
    assert(plainroot_ui_context_handle_event_v1(context, &event) == PLAINROOT_UI_RESULT_OK);
    event.type = PLAINROOT_UI_EVENT_POINTER_UP;
    // The modifiers from press survive a key being released before the button.
    event.modifiers = 0;
    assert(plainroot_ui_context_handle_event_v1(context, &event) == PLAINROOT_UI_RESULT_OK);
  };
  const auto drag = [&](size_t first, size_t last, uint32_t mods, bool cancel = false) {
    assert(plainroot_ui_context_layout_v1(context, &bounds) == PLAINROOT_UI_RESULT_OK);
    const auto send = [&](size_t index, uint32_t type) {
      plainroot_ui_rect_v1 rect{sizeof(rect), 0, 0, 0, 0};
      assert(plainroot_ui_widget_visual_bounds_v1(browser->rows[index].control, &rect) == PLAINROOT_UI_RESULT_OK);
      plainroot_ui_event_v1 event{};
      event.struct_size = sizeof(event);
      event.type = type;
      event.modifiers = mods;
      event.x = rect.x + rect.width / 2;
      event.y = rect.y + rect.height / 2;
      assert(plainroot_ui_context_handle_event_v1(context, &event) == PLAINROOT_UI_RESULT_OK);
    };
    const auto marked_before_drag = browser->marked;
    const auto checked = [&](const auto &row) {
      plainroot_ui_accessibility_info_v1 info{};
      info.struct_size = sizeof(info);
      assert(plainroot_ui_widget_accessibility_v1(row.control, &info) == PLAINROOT_UI_RESULT_OK);
      return (info.state & PLAINROOT_UI_WIDGET_STATE_CHECKED) != 0;
    };
    send(first, PLAINROOT_UI_EVENT_POINTER_DOWN);
    send(last, PLAINROOT_UI_EVENT_POINTER_MOVE);
    assert(checked(browser->rows[first]) && checked(browser->rows[last]));
    assert(browser->marked == marked_before_drag);
    if (cancel) {
      send(first, PLAINROOT_UI_EVENT_POINTER_MOVE);
      assert(checked(browser->rows[first]) && !checked(browser->rows[last]));
      key(PLAINROOT_UI_KEY_ESCAPE);
      for (const auto &row : browser->rows)
        assert(checked(row) == marked_before_drag.contains(row.entry.name));
    }
    send(last, PLAINROOT_UI_EVENT_POINTER_UP);
  };
  for (bool grid : {false, true}) {
    browser->set_grid(grid);
    click(0, 0);
    drag(1, 2, 0, true);
    assert(browser->marked == std::set<std::string>{"child"});
    drag(1, 2, PLAINROOT_UI_MODIFIER_CONTROL);
    assert(browser->marked.size() == 3);
    drag(2, 1, 0);
    const std::set<std::string> selected_files{"other.txt", "source.txt"};
    assert(browser->marked == selected_files && g_file_equal(browser->folder, root));
  }
  browser->set_grid(false);
  click(0, 0);
  assert(browser->marked.size() == 1);
  click(2, PLAINROOT_UI_MODIFIER_SHIFT);
  assert(browser->marked.size() == 3);
  click(1, PLAINROOT_UI_MODIFIER_CONTROL | PLAINROOT_UI_MODIFIER_SHIFT);
  assert(browser->marked.size() == 2 && !browser->marked.contains("other.txt"));
  key(PLAINROOT_UI_KEY_END);
  assert(browser->marked == std::set<std::string>{"source.txt"});
  key(PLAINROOT_UI_KEY_UP, PLAINROOT_UI_MODIFIER_SHIFT);
  assert(browser->marked.size() == 2 && browser->marked.contains("other.txt"));
  key(PLAINROOT_UI_KEY_HOME);
  key(PLAINROOT_UI_KEY_ENTER);
  assert(wait_until([&] { return !browser->pending && browser->history_index == 1; }));
  // The empty folder has no entry widget to receive Backspace.
  browser->go_back();
  assert(wait_until([&] { return !browser->pending && browser->history_index == 0; }));
  browser->select(browser->rows.back());
  browser->edit(Browser::Form::Rename);
  plainroot_ui_widget_set_text_v1(browser->name, "final.txt", 9);
  Browser::create_folder(browser.get(), nullptr);
  assert(wait_until([&] { return browser->selected && browser->selected->entry.name == "final.txt"; }));
  browser->select(browser->rows.back(), true);
  assert(browser->marked.size() == 2);
  browser->cut();
  assert(browser->cut_paths.size() == 2);
  browser->select(browser->rows.front());
  browser->open_selected();
  g_autofree char *conflict = g_build_filename(child_path, "other.txt", nullptr);
  assert(g_file_set_contents(conflict, "keep", -1, nullptr));
  browser->move_next();
  assert(wait_until([&] { return !browser->moving; }));
  assert(browser->cut_paths.size() == 2 && g_file_test(other, G_FILE_TEST_EXISTS));
  g_autofree char *bytes = nullptr;
  assert(g_file_get_contents(conflict, &bytes, nullptr, nullptr) && !strcmp(bytes, "keep"));
  assert(g_remove(conflict) == 0);
  browser->move_next();
  assert(wait_until([&] { return !browser->moving && browser->cut_paths.empty() && browser->rows.size() == 2; }));
  assert(!g_file_test(other, G_FILE_TEST_EXISTS));
  assert(g_remove(conflict) == 0);
  g_autofree char *final_path = g_build_filename(child_path, "final.txt", nullptr);
  assert(g_remove(final_path) == 0);
  g_autoptr(GFile) expected = g_file_new_for_path(child_path);
  assert(g_file_equal(browser->folder, expected));
  assert(!browser->selected);
  std::vector<std::string> scroll_files;
  for (int n = 0; n < 48; ++n) {
    scroll_files.push_back(std::string(child_path) + "/row" + std::to_string(n));
    assert(g_file_set_contents(scroll_files.back().c_str(), "x", 1, nullptr));
  }
  assert(wait_until([&] { return browser->rows.size() == 48; }));
  assert(plainroot_ui_context_layout_v1(context, &bounds) == PLAINROOT_UI_RESULT_OK);
  assert(plainroot_ui_scroll_area_set_offset_v1(browser->scroll, 0, 100) == PLAINROOT_UI_RESULT_OK);
  assert(g_remove(scroll_files.back().c_str()) == 0);
  scroll_files.pop_back();
  assert(wait_until([&] { return browser->rows.size() == 47; }));
  assert(plainroot_ui_context_layout_v1(context, &bounds) == PLAINROOT_UI_RESULT_OK);
  float x = 0, y = 0;
  assert(plainroot_ui_scroll_area_get_offset_v1(browser->scroll, &x, &y) == PLAINROOT_UI_RESULT_OK && y == 100);
  browser->resize(390, 844);
  browser->select(browser->rows.front());
  assert(plainroot_ui_widget_get_visible_v1(browser->preview_panel, &visible) ==
             PLAINROOT_UI_RESULT_OK && !visible);
  browser->apply_filter("ROW01");
  assert(wait_until([&] { return !browser->pending && browser->rows.empty(); }));
  browser->apply_filter("ROW10");
  assert(wait_until([&] { return !browser->pending && browser->rows.size() == 1; }));
  assert(browser->rows.front().entry.name == "row10");
  browser->apply_filter("");
  assert(wait_until([&] { return !browser->pending && browser->rows.size() == 47; }));
  for (const auto &file : scroll_files) assert(g_remove(file.c_str()) == 0);
  struct stat template_status{};
  assert(stat(hidden_path, &template_status) == 0);
  browser->show_templates({{hidden_path, "Suggested.txt", "", static_cast<guint32>(template_status.st_dev),
                            template_status.st_ino}});
  const std::string name = "Custom שלום.txt";
  assert(plainroot_ui_widget_set_text_v1(browser->name, name.c_str(), name.size()) == PLAINROOT_UI_RESULT_OK);
  assert(plainroot_ui_context_layout_v1(context, &bounds) == PLAINROOT_UI_RESULT_OK);
  assert(plainroot_ui_widget_accessibility_perform_action_v1(browser->form_submit,
      PLAINROOT_UI_ACCESSIBILITY_ACTION_DEFAULT) == PLAINROOT_UI_RESULT_OK);
  const auto templated = std::filesystem::path(child_path) / name;
  assert(wait_until([&] { return !browser->template_task && std::filesystem::exists(templated); }));
  g_autofree char *copied = nullptr;
  assert(g_file_get_contents(templated.c_str(), &copied, nullptr, nullptr) && !strcmp(copied, "example"));
  assert(g_remove(templated.c_str()) == 0);
  assert(g_rmdir(child_path) == 0);
  assert(wait_until([&] { return !browser->watch && !browser->pending && browser->rows.empty(); }));
  browser.reset();
  plainroot_ui_context_destroy(context);
  assert(g_remove(hidden_path) == 0);
  assert(g_rmdir(directory) == 0);
  assert(g_rmdir(gtk_config) == 0);
  assert(g_rmdir(config) == 0);
}
