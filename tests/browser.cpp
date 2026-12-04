#define main filemanager_main
#include "../src/main.cpp"
#undef main

#include <glib/gstdio.h>

#include <cassert>
#include <chrono>
#include <thread>

int main() {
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
  g_autofree char *hidden_path = g_build_filename(directory, ".hidden", nullptr);
  assert(g_file_set_contents(hidden_path, "example", -1, nullptr));
  auto browser = std::make_shared<Browser>();
  browser->context = context;
  assert(browser->create());
  g_autoptr(GFile) root = g_file_new_for_path(directory);
  browser->visit(root);
  for (int i = 0; i < 500 && browser->rows.empty(); ++i) {
    while (g_main_context_iteration(nullptr, false)) {}
    std::this_thread::sleep_for(std::chrono::milliseconds(2));
  }
  assert(browser->rows.size() == 1);
  plainroot_ui_rect_v1 bounds{sizeof(bounds), 0, 0, 1000, 720};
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
  browser->select(browser->rows[1]);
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
  }
  browser->open_selected();
  g_autoptr(GFile) expected = g_file_new_for_path(child_path);
  assert(g_file_equal(browser->folder, expected));
  assert(!browser->selected);
  assert(g_rmdir(child_path) == 0);
  assert(wait_until([&] { return !browser->watch && !browser->pending && browser->rows.empty(); }));
  browser.reset();
  plainroot_ui_context_destroy(context);
  assert(g_remove(hidden_path) == 0);
  assert(g_rmdir(directory) == 0);
}
