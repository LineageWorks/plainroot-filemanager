#include "files.hpp"

#include <plainroot/i18n/i18n.h>
#include <plainroot/toolkit/toolkit.h>
#include <plainroot/ui/ui.h>
#include <plainroot/ui/style.h>

#include <array>
#include <cstdio>
#include <cstring>
#include <memory>
#include <string_view>

namespace {

const char *tr(const char *message) {
  return plainroot_i18n_gettext_v1("plainroot-filemanager", message);
}

bool add(plainroot_ui_widget *parent, plainroot_ui_widget *child) {
  return plainroot_ui_widget_add_child_v1(parent, child) == PLAINROOT_UI_RESULT_OK;
}

using Widget = plainroot_ui_widget;

struct Browser : std::enable_shared_from_this<Browser> {
  struct Row {
    Browser *browser;
    files::Entry entry;
  };

  plainroot_ui_context *context = nullptr;
  plainroot_toolkit_window *window = nullptr;
  Widget *path = nullptr;
  Widget *status = nullptr;
  Widget *scroll = nullptr;
  Widget *listing = nullptr;
  Widget *form = nullptr;
  Widget *name = nullptr;
  Widget *up = nullptr;
  GFile *folder = nullptr;
  GCancellable *pending = nullptr;
  std::vector<Row> rows;

  ~Browser() {
    if (pending)
      g_cancellable_cancel(pending);
    g_clear_object(&pending);
    g_clear_object(&folder);
  }

  void redraw() {
    if (window)
      plainroot_toolkit_window_request_redraw(window);
  }

  void message(const char *text) {
    plainroot_ui_widget_set_text_v1(status, text, std::strlen(text));
    plainroot_ui_widget_set_visible_v1(status, *text != '\0');
    redraw();
  }

  Widget *button(const char *label, plainroot_ui_button_activated_fn action) {
    auto *control = plainroot_ui_button_create_v1(context, label, std::strlen(label), 0, action, this);
    plainroot_ui_button_set_style_v1(control, PLAINROOT_UI_BUTTON_STYLE_TEXT);
    return control;
  }

  bool create() {
    auto *padding = plainroot_ui_padding_create_v1(context, 12, 12, 12, 12, 1);
    auto *page = plainroot_ui_box_create_v1(context, PLAINROOT_UI_AXIS_VERTICAL, 8, 1);
    auto *toolbar = plainroot_ui_wrap_create_v1(context, 8, 4, 0);
    auto *home = button(tr("Home"), [](void *data, Widget *) {
      g_autoptr(GFile) target = g_file_new_for_path(g_get_home_dir());
      static_cast<Browser *>(data)->visit(target);
    });
    up = button(tr("Up"), [](void *data, Widget *) {
      auto &self = *static_cast<Browser *>(data);
      g_autoptr(GFile) parent = g_file_get_parent(self.folder);
      if (parent) self.visit(parent);
    });
    auto *refresh = button(tr("Refresh"), [](void *data, Widget *) {
      auto &self = *static_cast<Browser *>(data);
      self.visit(self.folder);
    });
    auto *new_folder = button(tr("New folder"), [](void *data, Widget *) {
      auto &self = *static_cast<Browser *>(data);
      plainroot_ui_widget_set_visible_v1(self.form, 1);
      plainroot_ui_widget_accessibility_perform_action_v1(self.name, PLAINROOT_UI_ACCESSIBILITY_ACTION_FOCUS);
      self.redraw();
    });
    path = plainroot_ui_label_create_v1(context, "", 0, PLAINROOT_UI_COLOR_ON_SURFACE_V3, 0);
    plainroot_ui_widget_set_text_direction_v1(path, PLAINROOT_UI_TEXT_LTR);
    form = plainroot_ui_adaptive_box_create_v1(context, PLAINROOT_UI_AXIS_VERTICAL,
                                               PLAINROOT_UI_AXIS_HORIZONTAL, 480, 8, 0);
    const char *hint = tr("Folder name");
    name = plainroot_ui_text_field_create_v1(context, "", 0, hint, std::strlen(hint),
                                              4096, 1, nullptr, nullptr);
    plainroot_ui_widget_set_accessible_name_v1(name, hint, std::strlen(hint));
    plainroot_ui_text_field_set_submit_callback_v1(name, create_folder, this);
    auto *create_button = button(tr("Create"), create_folder);
    plainroot_ui_button_set_style_v1(create_button, PLAINROOT_UI_BUTTON_STYLE_FILLED);
    auto *cancel = button(tr("Cancel"), [](void *data, Widget *) {
      auto &self = *static_cast<Browser *>(data);
      self.close_form();
      self.redraw();
    });
    status = plainroot_ui_label_create_v1(context, "", 0, PLAINROOT_UI_COLOR_ON_SURFACE_V3, 0);
    scroll = plainroot_ui_vertical_scroll_area_create_v1(context, 0, 0, 1);
    listing = plainroot_ui_box_create_v1(context, PLAINROOT_UI_AXIS_VERTICAL, 0, 1);
    close_form();
    return add(padding, page) && add(page, toolbar) && add(toolbar, home) &&
           add(toolbar, up) && add(toolbar, refresh) && add(toolbar, new_folder) &&
           add(page, path) && add(page, form) && add(form, name) &&
           add(form, create_button) && add(form, cancel) && add(page, status) &&
           add(page, scroll) && add(scroll, listing) &&
           plainroot_ui_context_set_root_v1(context, padding) == PLAINROOT_UI_RESULT_OK;
  }

  void close_form() {
    plainroot_ui_widget_set_visible_v1(form, 0);
    plainroot_ui_widget_set_text_v1(name, "", 0);
  }

  static void create_folder(void *data, Widget *) {
    auto &self = *static_cast<Browser *>(data);
    const char *text = nullptr;
    uint32_t length = 0;
    plainroot_ui_text_field_get_text_v1(self.name, &text, &length);
    std::string value(text ? text : "", length);
    if (!files::valid_folder_name(value)) {
      self.message(tr("Enter a single folder name."));
      return;
    }
    g_autoptr(GError) error = nullptr;
    g_autoptr(GFile) target = g_file_get_child_for_display_name(self.folder, value.c_str(), &error);
    if (!target) {
      self.message(error->message);
      return;
    }
    g_file_make_directory_async(target, G_PRIORITY_DEFAULT, nullptr,
        [](GObject *source, GAsyncResult *result, gpointer data) {
          std::unique_ptr<std::weak_ptr<Browser>> owner(static_cast<std::weak_ptr<Browser> *>(data));
          g_autoptr(GError) error = nullptr;
          const bool created = g_file_make_directory_finish(G_FILE(source), result, &error);
          g_autoptr(GFile) parent = g_file_get_parent(G_FILE(source));
          if (auto self = owner->lock(); self && g_file_equal(parent, self->folder)) {
            if (created) self->visit(parent);
            else self->message(error->message);
          }
        }, new std::weak_ptr<Browser>(self.weak_from_this()));
    self.close_form();
    self.redraw();
  }

  void visit(GFile *target) {
    if (pending) g_cancellable_cancel(pending);
    g_clear_object(&pending);
    pending = g_cancellable_new();
    g_set_object(&folder, target);
    close_form();
    g_autofree char *display = g_file_get_parse_name(folder);
    plainroot_ui_widget_set_text_v1(path, display, std::strlen(display));
    g_autoptr(GFile) parent = g_file_get_parent(folder);
    plainroot_ui_widget_set_enabled_v1(up, parent != nullptr);
    plainroot_ui_widget_set_visible_v1(listing, 0);
    message(tr("Loading folder…"));
    g_autoptr(GTask) task = g_task_new(folder, pending, loaded,
                                        new std::weak_ptr<Browser>(weak_from_this()));
    g_task_run_in_thread(task, [](GTask *job, gpointer source, gpointer, GCancellable *cancel) {
      auto entries = std::make_unique<std::vector<files::Entry>>();
      GError *error = nullptr;
      if (!files::list_directory(G_FILE(source), cancel, *entries, &error)) {
        g_task_return_error(job, error);
        return;
      }
      g_task_return_pointer(job, entries.release(), [](gpointer data) {
        delete static_cast<std::vector<files::Entry> *>(data);
      });
    });
  }

  static void loaded(GObject *, GAsyncResult *result, gpointer data) {
    std::unique_ptr<std::weak_ptr<Browser>> owner(static_cast<std::weak_ptr<Browser> *>(data));
    auto self = owner->lock();
    auto *task = G_TASK(result);
    if (!self || g_task_get_cancellable(task) != self->pending)
      return;
    g_autoptr(GError) error = nullptr;
    std::unique_ptr<std::vector<files::Entry>> entries(
        static_cast<std::vector<files::Entry> *>(g_task_propagate_pointer(task, &error)));
    if (!entries) {
      self->message(error->message);
      return;
    }
    self->show_entries(*entries);
  }

  void show_entries(std::vector<files::Entry> &entries) {
    plainroot_ui_widget_destroy_subtree_v1(listing);
    rows.clear();
    rows.reserve(entries.size());
    listing = plainroot_ui_box_create_v1(context, PLAINROOT_UI_AXIS_VERTICAL, 0, 1);
    add(scroll, listing);
    for (auto &entry : entries) {
      auto &row = rows.emplace_back(this, std::move(entry));
      auto *line = plainroot_ui_box_create_v1(context, PLAINROOT_UI_AXIS_HORIZONTAL, 8, 0);
      auto *icon = plainroot_ui_icon_create_v2(context,
          row.entry.directory ? PLAINROOT_UI_ICON_FOLDER : PLAINROOT_UI_ICON_INSERT_DRIVE_FILE,
          20, PLAINROOT_UI_COLOR_ON_SURFACE_V3, nullptr, 0, 1, 0);
      auto *open = plainroot_ui_button_create_v1(context, row.entry.display_name.c_str(),
          row.entry.display_name.size(), 1, activate, &row);
      plainroot_ui_button_set_style_v1(open, PLAINROOT_UI_BUTTON_STYLE_TEXT);
      plainroot_ui_button_set_text_alignment_v1(open, PLAINROOT_UI_ALIGN_START);
      add(listing, line);
      add(line, icon);
      add(line, open);
    }
    plainroot_ui_scroll_area_set_offset_v1(scroll, 0, 0);
    message(entries.empty() ? tr("This folder is empty.") : "");
  }

  static void activate(void *data, Widget *) {
    const auto &row = *static_cast<Row *>(data);
    Browser &self = *row.browser;
    g_autoptr(GFile) target = g_file_get_child(self.folder, row.entry.name.c_str());
    if (row.entry.directory) {
      self.visit(target);
      return;
    }
    g_autofree char *uri = g_file_get_uri(target);
    g_app_info_launch_default_for_uri_async(uri, nullptr, nullptr,
        [](GObject *, GAsyncResult *result, gpointer data) {
          std::unique_ptr<std::weak_ptr<Browser>> owner(static_cast<std::weak_ptr<Browser> *>(data));
          g_autoptr(GError) error = nullptr;
          if (!g_app_info_launch_default_for_uri_finish(result, &error))
            if (auto self = owner->lock()) self->message(error->message);
        }, new std::weak_ptr<Browser>(self.weak_from_this()));
  }
};

} // namespace

int main(int argc, char **argv) {
  std::array<char, 512> error{};
  plainroot_i18n_options_v1 locale{};
  locale.struct_size = sizeof(locale);
  locale.fallback_language_tag = "en";
  if (plainroot_i18n_initialize_v1(&locale, error.data(), error.size()) != PLAINROOT_I18N_RESULT_OK ||
      plainroot_i18n_bind_domain_v1("plainroot-filemanager", nullptr, error.data(), error.size()) !=
          PLAINROOT_I18N_RESULT_OK) {
    std::fprintf(stderr, "%s\n", error.data());
    return 1;
  }
  if (argc > 2 || (argc == 2 && std::string_view(argv[1]) == "--help")) {
    std::fprintf(argc > 2 ? stderr : stdout, "%s\n", tr("Usage: plainroot-filemanager [DIRECTORY]"));
    return argc > 2 ? 2 : 0;
  }
  const char *language = plainroot_i18n_language_tag_v1();
  plainroot_toolkit_font_resolver_options_v1 font_options{};
  font_options.struct_size = sizeof(font_options);
  font_options.language = language;
  auto *fonts = plainroot_toolkit_font_set_create_v1(&font_options);
  plainroot_ui_context_options_v5 ui{};
  ui.struct_size = sizeof(ui);
  ui.base.struct_size = sizeof(ui.base);
  ui.base.base.struct_size = sizeof(ui.base.base);
  ui.base.base.base.struct_size = sizeof(ui.base.base.base);
  auto &text = ui.base.base.base.base;
  text.struct_size = sizeof(text);
  text.language = language;
  text.text_direction = plainroot_i18n_get_layout_direction_v1() == PLAINROOT_I18N_LAYOUT_DIRECTION_RTL
                            ? PLAINROOT_UI_TEXT_RTL : PLAINROOT_UI_TEXT_LTR;
  auto *context = fonts ? plainroot_toolkit_ui_context_create_with_fonts_v1(fonts, &ui) : nullptr;
  plainroot_toolkit_font_set_destroy(fonts);
  plainroot_toolkit_application_options_v1 options{};
  options.struct_size = sizeof(options);
  auto *app = plainroot_toolkit_application_create_v1(&options, error.data(), error.size());
  auto browser = std::make_shared<Browser>();
  browser->context = context;

  plainroot_toolkit_window_options_v1 window{};
  window.struct_size = sizeof(window);
  window.app_id = "org.plainroot.FileManager";
  window.title = tr("File Manager");
  window.initial_width = 960;
  window.initial_height = 640;
  window.minimum_width = 320;
  window.minimum_height = 280;
  window.ui_context = context;
  if (context)
    plainroot_ui_context_theme_color_v5(context, PLAINROOT_UI_COLOR_SURFACE_V3, window.clear_color);
  int code = 1;
  if (app && context && browser->create() &&
      plainroot_toolkit_window_create_v1(app, &window, nullptr, nullptr, &browser->window,
                                          error.data(), error.size()) == PLAINROOT_TOOLKIT_RESULT_OK) {
    g_autoptr(GFile) start = g_file_new_for_path(argc == 2 ? argv[1] : g_get_home_dir());
    browser->visit(start);
    code = plainroot_toolkit_application_run_v1(app, error.data(), error.size()) == PLAINROOT_TOOLKIT_RESULT_OK ? 0 : 1;
    plainroot_toolkit_window_destroy(browser->window);
  }
  if (code) std::fprintf(stderr, "%s\n", error[0] ? error.data() : tr("Could not start the file manager."));
  browser.reset();
  plainroot_toolkit_application_destroy(app);
  plainroot_ui_context_destroy(context);
  return code;
}
