#include "files.hpp"

#include <plainroot/i18n/i18n.h>
#include <plainroot/toolkit/toolkit.h>
#include <plainroot/toolkit/file_preview.h>
#include <plainroot/toolkit/directory_watch.h>
#include <plainroot/toolkit/file_actions.h>
#include <plainroot/ui/ui.h>
#include <plainroot/ui/style.h>

#include <algorithm>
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

std::string display_size(goffset size) {
  static constexpr const char *units[] = {"B", "KiB", "MiB", "GiB", "TiB", "PiB", "EiB"};
  double value = size < 0 ? 0 : static_cast<double>(size);
  unsigned unit = 0;
  while (value >= 1024 && unit + 1 < std::size(units)) {
    value /= 1024;
    ++unit;
  }
  char number[G_ASCII_DTOSTR_BUF_SIZE];
  g_ascii_formatd(number, sizeof(number), unit ? "%.1f" : "%.0f", value);
  return std::string(number) + " " + units[unit];
}

struct Browser : std::enable_shared_from_this<Browser> {
  struct Row {
    Browser *browser;
    files::Entry entry;
    Widget *control = nullptr;
  };

  plainroot_ui_context *context = nullptr;
  plainroot_toolkit_window *window = nullptr;
  plainroot_toolkit_application *application = nullptr;
  plainroot_toolkit_file_actions *actions = nullptr;
  struct Crumb { Browser *browser; GFile *file; ~Crumb() { g_object_unref(file); } };
  Widget *path = nullptr;
  Widget *path_holder = nullptr;
  Widget *sidebar = nullptr;
  Widget *places_button = nullptr;
  Widget *places_menu = nullptr;
  Widget *open_button = nullptr;
  Widget *actions_button = nullptr;
  Widget *list_button = nullptr;
  Widget *grid_button = nullptr;
  Widget *hidden_button = nullptr;
  Widget *preview_content = nullptr;
  Widget *info_name = nullptr;
  Widget *info_type = nullptr;
  Widget *info_size = nullptr;
  Widget *info_modified = nullptr;
  Widget *preview_heading = nullptr;
  Widget *preview_panel = nullptr;
  plainroot_toolkit_file_preview *preview = nullptr;
  bool grid = false;
  bool show_hidden = false;
  Row *selected = nullptr;
  std::vector<std::unique_ptr<Crumb>> crumbs;
  std::vector<std::unique_ptr<Crumb>> places;
  Widget *status = nullptr;
  Widget *scroll = nullptr;
  Widget *listing = nullptr;
  Widget *form = nullptr;
  Widget *name = nullptr;
  Widget *up = nullptr;
  GFile *folder = nullptr;
  plainroot_toolkit_directory_watch *watch = nullptr;
  bool refresh_again = false;
  GCancellable *pending = nullptr;
  std::vector<Row> rows;

  ~Browser() {
    plainroot_toolkit_directory_watch_destroy_v1(watch);
    if (actions) plainroot_toolkit_file_actions_destroy_v1(actions);
    if (preview) plainroot_toolkit_file_preview_destroy_v1(preview);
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
    places_button = button(tr("Places"), [](void *data, Widget *) {
      auto &self = *static_cast<Browser *>(data);
      plainroot_ui_menu_set_open_v1(self.places_menu, 1);
      self.redraw();
    });
    places_menu = plainroot_ui_menu_create_v1(context, places_button, 0);
    plainroot_ui_menu_set_owner_v1(places_menu, padding);
    auto go_home = [](void *data, Widget *) {
      auto &self = *static_cast<Browser *>(data);
      g_autoptr(GFile) target = g_file_new_for_path(g_get_home_dir());
      self.visit(target);
    };
    auto go_root = [](void *data, Widget *) {
      auto &self = *static_cast<Browser *>(data);
      g_autoptr(GFile) target = g_file_new_for_path("/");
      self.visit(target);
    };
    const char *home_label = tr("Home"), *root_label = tr("File system");
    add(places_menu, plainroot_ui_menu_item_create_v1(context, home_label, std::strlen(home_label), 0, go_home, this));
    add(places_menu, plainroot_ui_menu_item_create_v1(context, root_label, std::strlen(root_label), 0, go_root, this));
    sidebar = plainroot_ui_box_create_v1(context, PLAINROOT_UI_AXIS_VERTICAL, 4, 0);
    auto *places_heading = plainroot_ui_label_create_v1(context, tr("Places"), std::strlen(tr("Places")), PLAINROOT_UI_COLOR_ON_SURFACE_V3, 0);
    plainroot_ui_label_set_typography_v1(places_heading, PLAINROOT_UI_LABEL_TITLE_SMALL);
    add(sidebar, places_heading);
    add(sidebar, button(home_label, go_home));
    add(sidebar, button(root_label, go_root));
    struct Place { GUserDirectory directory; const char *label; };
    const Place standard[] = {{G_USER_DIRECTORY_DESKTOP, tr("Desktop")},
                              {G_USER_DIRECTORY_DOCUMENTS, tr("Documents")},
                              {G_USER_DIRECTORY_DOWNLOAD, tr("Downloads")},
                              {G_USER_DIRECTORY_MUSIC, tr("Music")},
                              {G_USER_DIRECTORY_PICTURES, tr("Pictures")},
                              {G_USER_DIRECTORY_VIDEOS, tr("Videos")}};
    for (const auto &place : standard) {
      const char *directory = g_get_user_special_dir(place.directory);
      if (!directory || !*directory || std::strcmp(directory, g_get_home_dir()) == 0) continue;
      auto item = std::make_unique<Crumb>();
      item->browser = this; item->file = g_file_new_for_path(directory);
      auto go = [](void *data, Widget *) {
        auto *item = static_cast<Crumb *>(data);
        item->browser->visit(item->file);
      };
      add(places_menu, plainroot_ui_menu_item_create_v1(context, place.label, std::strlen(place.label), 0, go, item.get()));
      auto *control = plainroot_ui_button_create_v1(context, place.label, std::strlen(place.label), 0, go, item.get());
      plainroot_ui_button_set_style_v1(control, PLAINROOT_UI_BUTTON_STYLE_TEXT);
      add(sidebar, control);
      places.push_back(std::move(item));
    }
    path_holder = plainroot_ui_box_create_v1(context, PLAINROOT_UI_AXIS_VERTICAL, 0, 0);
    path = plainroot_ui_wrap_create_v1(context, 2, 0, 0);
    add(path_holder, path);
    list_button = plainroot_ui_chip_create_v1(context, PLAINROOT_UI_CHIP_FILTER, tr("List"), std::strlen(tr("List")), 1, 0,
      [](void *data, Widget *) { static_cast<Browser *>(data)->set_grid(false); }, this);
    grid_button = plainroot_ui_chip_create_v1(context, PLAINROOT_UI_CHIP_FILTER, tr("Grid"), std::strlen(tr("Grid")), 0, 0,
      [](void *data, Widget *) { static_cast<Browser *>(data)->set_grid(true); }, this);
    hidden_button = plainroot_ui_chip_create_v1(context, PLAINROOT_UI_CHIP_FILTER,
        tr("Show hidden"), std::strlen(tr("Show hidden")), 0, 0,
        [](void *data, Widget *control) {
          auto &self = *static_cast<Browser *>(data);
          uint32_t checked = 0;
          plainroot_ui_chip_get_selected_v1(control, &checked);
          self.show_hidden = checked;
          if (self.folder) self.visit(self.folder);
        }, this);
    plainroot_toolkit_file_action_labels_v1 action_labels{};
    action_labels.struct_size = sizeof(action_labels);
    action_labels.open = tr("Open");
    action_labels.open_with = tr("Open With…");
    action_labels.copy = tr("Copy");
    action_labels.paste = tr("Paste");
    action_labels.remove = tr("Delete");
    action_labels.properties = tr("Properties");
    action_labels.no_apps = tr("No applications available");
    action_labels.no_files = tr("No files to paste");
    action_labels.type = tr("Type");
    action_labels.size = tr("Size");
    action_labels.modified = tr("Modified");
    action_labels.location = tr("Location");
    action_labels.close = tr("Close");
    action_labels.owner = tr("Owner");
    action_labels.permissions = tr("Permissions");
    action_labels.permanent_delete_prompt = tr("Trash is unavailable here. Permanently delete this item?");
    action_labels.cancel = tr("Cancel");
    actions = plainroot_toolkit_file_actions_create_v1(context, application, &action_labels,
      [](void *data, uint32_t event, const char *path, const char *message) {
        auto &self = *static_cast<Browser *>(data);
        if (event == PLAINROOT_TOOLKIT_FILE_ACTION_OPEN) self.open_selected();
        else if (event == PLAINROOT_TOOLKIT_FILE_ACTION_CHANGED && path && self.folder) {
          g_autoptr(GFile) changed = g_file_new_for_path(path);
          if (g_file_equal(changed, self.folder)) self.refresh_folder();
        } else if (event == PLAINROOT_TOOLKIT_FILE_ACTION_ERROR && message) self.message(message);
        else if (event == PLAINROOT_TOOLKIT_FILE_ACTION_REDRAW) self.redraw();
      }, this);
    if (!actions) return false;
    actions_button = button(tr("File actions"), [](void *data, Widget *anchor) {
      static_cast<Browser *>(data)->show_actions(anchor);
    });
    open_button = button(tr("Open"), [](void *data, Widget *) { static_cast<Browser *>(data)->open_selected(); });
    plainroot_ui_widget_set_enabled_v1(open_button, 0);
    preview = plainroot_toolkit_file_preview_create_v1(context, tr("File preview"), tr("Loading preview…"), tr("Preview unavailable"), tr("Preview truncated"), tr("Empty file"));
    if (!preview) return false;
    preview_panel = plainroot_ui_box_create_v1(context, PLAINROOT_UI_AXIS_VERTICAL, 8, 0);
    preview_heading = plainroot_ui_label_create_v1(context, tr("Preview"), std::strlen(tr("Preview")), PLAINROOT_UI_COLOR_ON_SURFACE_V3, 0);
    add(preview_panel, preview_heading);
    preview_content = plainroot_toolkit_file_preview_widget_v1(preview);
    add(preview_panel, preview_content);
    auto *info_heading = plainroot_ui_label_create_v1(context, tr("Information"), std::strlen(tr("Information")), PLAINROOT_UI_COLOR_ON_SURFACE_V3, 0);
    plainroot_ui_label_set_typography_v1(info_heading, PLAINROOT_UI_LABEL_TITLE_SMALL);
    add(preview_panel, info_heading);
    auto info_row = [&](const char *title, Widget **value) {
      auto *line = plainroot_ui_box_create_v1(context, PLAINROOT_UI_AXIS_VERTICAL, 2, 0);
      auto *label = plainroot_ui_label_create_v1(context, title, std::strlen(title), PLAINROOT_UI_COLOR_ON_SURFACE_V3, 0);
      *value = plainroot_ui_label_create_v1(context, "", 0, PLAINROOT_UI_COLOR_ON_SURFACE_V3, 0);
      add(preview_panel, line);
      add(line, label);
      add(line, *value);
    };
    info_row(tr("Name"), &info_name);
    info_row(tr("Type"), &info_type);
    info_row(tr("Size"), &info_size);
    info_row(tr("Modified"), &info_modified);
    plainroot_ui_widget_set_visible_v1(preview_panel, 0);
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
    auto *body = plainroot_ui_box_create_v1(context, PLAINROOT_UI_AXIS_HORIZONTAL, 12, 1);
    auto *content = plainroot_ui_adaptive_box_create_v1(context, PLAINROOT_UI_AXIS_VERTICAL, PLAINROOT_UI_AXIS_HORIZONTAL, 600, 12, 1);
    return add(padding, page) && add(page, toolbar) && add(toolbar, places_button) &&
           add(toolbar, up) && add(toolbar, refresh) && add(toolbar, new_folder) &&
           add(toolbar, list_button) && add(toolbar, grid_button) && add(toolbar, hidden_button) && add(toolbar, actions_button) && add(toolbar, open_button) &&
           add(page, path_holder) && add(page, form) && add(form, name) &&
           add(form, create_button) && add(form, cancel) && add(page, status) &&
           add(page, body) && add(body, sidebar) && add(body, content) &&
           add(content, scroll) && add(scroll, listing) && add(content, preview_panel) &&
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
    plainroot_toolkit_file_actions_close_v1(actions);
    if (pending) g_cancellable_cancel(pending);
    g_clear_object(&pending);
    pending = g_cancellable_new();
    g_set_object(&folder, target);
    refresh_again = false;
    plainroot_toolkit_directory_watch_destroy_v1(watch);
    start_directory_watch();
    close_form();
    selected = nullptr;
    plainroot_ui_scroll_area_set_offset_v1(scroll, 0, 0);
    plainroot_ui_widget_set_enabled_v1(open_button, 0);
    plainroot_ui_widget_set_enabled_v1(list_button, 0);
    plainroot_ui_widget_set_enabled_v1(grid_button, 0);
    plainroot_ui_widget_set_visible_v1(preview_panel, 0);
    plainroot_toolkit_file_preview_select_v1(preview, nullptr);
    plainroot_ui_widget_remove_child_v1(path_holder, path);
    plainroot_ui_widget_destroy_subtree_v1(path);
    crumbs.clear();
    path = plainroot_ui_wrap_create_v1(context, 2, 0, 0);
    add(path_holder, path);
    std::vector<GFile *> ancestors;
    for (GFile *part = G_FILE(g_object_ref(folder)); part;) {
      ancestors.push_back(part);
      part = g_file_get_parent(part);
    }
    for (auto it = ancestors.rbegin(); it != ancestors.rend(); ++it) {
      if (it != ancestors.rbegin()) {
        auto *separator = plainroot_ui_label_create_v1(context, "/", 1, PLAINROOT_UI_COLOR_ON_SURFACE_V3, 0);
        add(path, separator);
      }
      auto crumb = std::make_unique<Crumb>();
      crumb->browser = this; crumb->file = *it;
      g_autofree char *basename = g_file_get_basename(*it);
      g_autofree char *label = basename ? g_filename_display_name(basename) : nullptr;
      const char *text = label ? label : "/";
      auto *control = plainroot_ui_button_create_v1(context, text, std::strlen(text), 0,
        [](void *data, Widget *) { auto *c = static_cast<Crumb *>(data); c->browser->visit(c->file); }, crumb.get());
      plainroot_ui_button_set_style_v1(control, PLAINROOT_UI_BUTTON_STYLE_TEXT);
      add(path, control);
      crumbs.push_back(std::move(crumb));
    }
    g_autoptr(GFile) parent = g_file_get_parent(folder);
    plainroot_ui_widget_set_enabled_v1(up, parent != nullptr);
    plainroot_ui_widget_remove_child_v1(scroll, listing);
    plainroot_ui_widget_destroy_subtree_v1(listing);
    rows.clear();
    listing = plainroot_ui_box_create_v1(context, PLAINROOT_UI_AXIS_VERTICAL, 0, 1);
    add(scroll, listing);
    plainroot_ui_widget_set_visible_v1(listing, 0);
    message(tr("Loading folder…"));
    load_entries();
  }

  void start_directory_watch() {
    g_autofree char *native_path = g_file_get_path(folder);
    watch = plainroot_toolkit_directory_watch_create_v1(native_path,
        [](void *data, int unavailable) {
          auto &self = *static_cast<Browser *>(data);
          if (unavailable) {
            plainroot_toolkit_directory_watch_destroy_v1(self.watch);
            self.watch = nullptr;
          }
          self.refresh_folder();
        }, this);
  }

  void refresh_folder() {
    if (pending) { refresh_again = true; return; }
    pending = g_cancellable_new();
    load_entries();
  }

  void load_entries() {
    g_autoptr(GTask) task = g_task_new(folder, pending, loaded,
                                        new std::weak_ptr<Browser>(weak_from_this()));
    g_task_set_task_data(task, GINT_TO_POINTER(show_hidden), nullptr);
    g_task_run_in_thread(task, [](GTask *job, gpointer source, gpointer task_data, GCancellable *cancel) {
      auto entries = std::make_unique<std::vector<files::Entry>>();
      GError *error = nullptr;
      if (!files::list_directory(G_FILE(source), cancel, *entries, &error, GPOINTER_TO_INT(task_data))) {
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
    g_clear_object(&self->pending);
    plainroot_ui_widget_set_enabled_v1(self->list_button, 1);
    plainroot_ui_widget_set_enabled_v1(self->grid_button, 1);
    g_autoptr(GError) error = nullptr;
    std::unique_ptr<std::vector<files::Entry>> entries(
        static_cast<std::vector<files::Entry> *>(g_task_propagate_pointer(task, &error)));
    if (!entries) {
      std::vector<files::Entry> empty;
      self->show_entries(empty);
      self->message(error->message);
    } else {
      if (!self->watch) {
        self->start_directory_watch();
        if (self->watch) self->refresh_again = true;
      }
      self->show_entries(*entries);
    }
    if (self->refresh_again) {
      self->refresh_again = false;
      self->refresh_folder();
    }
  }

  void show_entries(std::vector<files::Entry> &entries) {
    const std::string selected_name = selected ? selected->entry.name : std::string();
    selected = nullptr;
    plainroot_toolkit_file_actions_close_v1(actions);
    plainroot_ui_widget_remove_child_v1(scroll, listing);
    plainroot_ui_widget_destroy_subtree_v1(listing);
    rows.clear();
    rows.reserve(entries.size());
    listing = grid ? plainroot_ui_adaptive_grid_create_v1(context, 150, 8, 8, 8, 1) :
                     plainroot_ui_box_create_v1(context, PLAINROOT_UI_AXIS_VERTICAL, 0, 1);
    add(scroll, listing);
    for (auto &entry : entries) {
      auto &row = rows.emplace_back(this, std::move(entry));
      row.control = plainroot_ui_selection_tile_create_v1(context,
          row.entry.directory ? PLAINROOT_UI_ICON_FOLDER : PLAINROOT_UI_ICON_INSERT_DRIVE_FILE,
          row.entry.display_name.c_str(), row.entry.display_name.size(), grid, 0, 0, activate, &row);
      plainroot_ui_widget_set_click_handlers_v1(row.control, activate,
          [](void *data, Widget *) {
            auto &row = *static_cast<Row *>(data);
            row.browser->select(row);
            row.browser->open_selected();
          }, &row);
      add(listing, row.control);
    }
    if (!selected_name.empty()) {
      const auto found = std::find_if(rows.begin(), rows.end(), [&](const Row &row) {
        return row.entry.name == selected_name;
      });
      if (found != rows.end()) select(*found);
      else {
        plainroot_ui_widget_set_enabled_v1(open_button, 0);
        plainroot_ui_widget_set_visible_v1(preview_panel, 0);
        plainroot_toolkit_file_preview_select_v1(preview, nullptr);
      }
    }
    message(entries.empty() ? tr("This folder is empty.") : "");
  }

  void set_grid(bool enabled) {
    grid = enabled;
    plainroot_ui_chip_set_selected_v1(list_button, !grid);
    plainroot_ui_chip_set_selected_v1(grid_button, grid);
    std::vector<files::Entry> entries;
    for (const auto &row : rows) entries.push_back(row.entry);
    show_entries(entries);
  }

  void select(Row &row) {
    Browser &self = *this;
    for (auto &item : self.rows) plainroot_ui_selection_tile_set_selected_v1(item.control, &item == &row);
    self.selected = &row;
    plainroot_ui_widget_set_enabled_v1(self.open_button, 1);
    plainroot_ui_widget_set_visible_v1(self.preview_panel, 1);
    plainroot_ui_widget_set_visible_v1(self.preview_heading, !row.entry.directory);
    plainroot_ui_widget_set_visible_v1(self.preview_content, !row.entry.directory);
    auto set_info = [](Widget *widget, const char *value) {
      plainroot_ui_widget_set_text_v1(widget, value, std::strlen(value));
    };
    set_info(self.info_name, row.entry.display_name.c_str());
    g_autofree char *type = row.entry.directory ? nullptr : g_content_type_get_description(row.entry.content_type.c_str());
    set_info(self.info_type, row.entry.directory ? tr("Folder") : (type ? type : tr("File")));
    const std::string size = row.entry.directory ? "—" : display_size(row.entry.size);
    set_info(self.info_size, size.c_str());
    g_autoptr(GDateTime) modified = row.entry.modified >= 0 ? g_date_time_new_from_unix_local(row.entry.modified) : nullptr;
    g_autofree char *date = modified ? g_date_time_format(modified, "%x %X") : nullptr;
    set_info(self.info_modified, date ? date : "—");
    g_autoptr(GFile) target = g_file_get_child(self.folder, row.entry.name.c_str());
    g_autofree char *native = row.entry.directory ? nullptr : g_file_get_path(target);
    plainroot_toolkit_file_preview_select_v1(self.preview, native);
    self.redraw();
  }

  static void activate(void *data, Widget *anchor) {
    auto &row = *static_cast<Row *>(data);
    row.browser->select(row);
    row.browser->show_actions(anchor);
  }

  void show_actions(Widget *anchor) {
    g_autofree char *directory = folder ? g_file_get_path(folder) : nullptr;
    if (!directory) return;
    g_autoptr(GFile) target = selected ? g_file_get_child(folder, selected->entry.name.c_str()) : nullptr;
    g_autofree char *path = target ? g_file_get_path(target) : nullptr;
    plainroot_toolkit_file_actions_show_v1(actions, anchor, path, directory);
    redraw();
  }

  void open_selected() {
    if (!selected) return;
    g_autoptr(GFile) target = g_file_get_child(folder, selected->entry.name.c_str());
    if (selected->entry.directory) { visit(target); return; }
    Browser &self = *this;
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
  browser->application = app;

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
    plainroot_toolkit_file_actions_set_window_v1(browser->actions, browser->window, text.text_direction);
    plainroot_toolkit_file_preview_set_window_v1(browser->preview, browser->window);
    plainroot_toolkit_window_set_ready_callback_v1(browser->window,
      [](void *data, plainroot_toolkit_window *ready_window) {
        auto &self = *static_cast<Browser *>(data);
        plainroot_toolkit_file_preview_set_window_v1(self.preview, ready_window);
      }, browser.get());
    plainroot_toolkit_window_set_resize_callback_v1(browser->window,
      [](void *data, plainroot_toolkit_window *, const plainroot_toolkit_window_state_v1 *, const plainroot_ui_rect_v1 *bounds) {
        auto &self = *static_cast<Browser *>(data);
        const bool wide = bounds->width >= 720;
        plainroot_ui_widget_set_visible_v1(self.sidebar, wide);
        plainroot_ui_widget_set_visible_v1(self.places_button, !wide);
      }, browser.get());
    browser->visit(start);
    code = plainroot_toolkit_application_run_v1(app, error.data(), error.size()) == PLAINROOT_TOOLKIT_RESULT_OK ? 0 : 1;
    plainroot_toolkit_file_actions_destroy_v1(browser->actions);
    browser->actions = nullptr;
    plainroot_toolkit_file_preview_destroy_v1(browser->preview);
    browser->preview = nullptr;
    plainroot_toolkit_window_destroy(browser->window);
  }
  if (code) std::fprintf(stderr, "%s\n", error[0] ? error.data() : tr("Could not start the file manager."));
  browser.reset();
  plainroot_toolkit_application_destroy(app);
  plainroot_ui_context_destroy(context);
  return code;
}
