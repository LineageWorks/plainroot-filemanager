#include "files.hpp"

#include <plainroot/i18n/i18n.h>
#include <plainroot/image/image.h>
#include <plainroot/toolkit/toolkit.h>
#include <plainroot/toolkit/browser_navigation.hpp>
#include <plainroot/toolkit/file_preview.h>
#include <plainroot/toolkit/tile_images.h>
#include <plainroot/toolkit/directory_watch.h>
#include <plainroot/toolkit/file_actions.h>
#include <plainroot/toolkit/file_bookmarks.h>
#include <plainroot/ui/ui.h>
#include <plainroot/ui/style.h>

#include <algorithm>
#include <array>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <limits>
#include <memory>
#include <set>
#include <glib-unix.h>
#include <plainroot/storage/client.h>
#include <string_view>
#include <unistd.h>

namespace {

const char *tr(const char *message) {
  return plainroot_i18n_gettext_v1("plainroot-filemanager", message);
}

const char *tr_count(const char *singular, const char *plural, size_t count) {
  return plainroot_i18n_ngettext_v1("plainroot-filemanager", singular, plural, count);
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

std::string hyprland_controller() {
  const auto *instance = g_getenv("HYPRLAND_INSTANCE_SIGNATURE");
  if (!instance || !*instance) return {};
  const std::filesystem::path name(instance);
  if (name != name.filename() || name == "." || name == "..") return {};
  const auto socket = std::filesystem::path(g_get_user_runtime_dir()) / "hypr" / name / ".socket.sock";
  std::error_code error;
  if (!std::filesystem::is_socket(socket, error)) return {};
  g_autofree char *program = g_find_program_in_path("hyprctl");
  return program ? program : "";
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
  plainroot_toolkit_app_bar *app_bar = nullptr;
  plainroot_toolkit_file_actions *actions = nullptr;
  struct Crumb { Browser *browser; GFile *file; ~Crumb() { g_object_unref(file); } };
  struct PlaceControl { Widget *slot; Widget *labeled; Widget *icon; };
  struct DirectoryPlace { Crumb target; Widget *menu; Widget *sidebar; };
  using DirectoryPlaces = std::vector<std::unique_ptr<DirectoryPlace>>;
  Widget *padding = nullptr;
  Widget *address = nullptr;
  Widget *main_body = nullptr;
  Widget *footer = nullptr;
  Widget *path = nullptr;
  Widget *path_holder = nullptr;
  Widget *sidebar = nullptr;
  Widget *places_viewport = nullptr;
  Widget *places_heading = nullptr;
  Widget *places_button = nullptr;
  Widget *places_menu = nullptr;
  Widget *folder_heading = nullptr;
  Widget *item_count = nullptr;
  Widget *selected_count = nullptr;
  Widget *open_button = nullptr;
  Widget *open_menu_item = nullptr;
  Widget *new_menu_item = nullptr;
  Widget *template_menu_item = nullptr;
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
  Widget *preview_slot = nullptr;
  Widget *preview_button = nullptr;
  Widget *close_preview = nullptr;
  plainroot_toolkit_file_preview *preview = nullptr;
  bool show_preview = true;
  bool preview_in_sheet = false;
  float window_width = 960;
  float window_height = 640;
  bool grid = false;
  bool updating_view_controls = false;
  bool show_hidden = false;
  plainroot_toolkit_tile_images *tiles{};
  Row *selected = nullptr;
  std::vector<std::unique_ptr<Crumb>> crumbs;
  DirectoryPlaces standard_places, bookmark_places, drive_places;
  Widget *status = nullptr;
  Widget *scroll = nullptr;
  Widget *listing = nullptr;
  Widget *form = nullptr;
  Widget *form_label = nullptr;
  Widget *name = nullptr;
  Widget *template_slot = nullptr, *template_choice = nullptr;
  Widget *up = nullptr;
  Widget *clear_filter = nullptr;
  GFile *folder = nullptr;
  plainroot_toolkit_directory_watch *watch = nullptr;
  bool refresh_again = false;
  GCancellable *pending = nullptr;
  GCancellable *template_task = nullptr;
  std::vector<files::FileTemplate> file_templates;
  std::vector<Row> rows;
  std::string filter;

  Widget *back{}, *forward{}, *form_submit{}, *tools_menu{}, *multi_button{}, *new_button{};
  Widget *rename_button{}, *copy_button{}, *cut_button{}, *move_button{}, *restore_button{}, *original{}, *deleted{};
  Widget *original_line{}, *deleted_line{};
  std::vector<std::string> history, cut_paths, mounts;
  std::set<std::string> marked, reveal_names;
  std::string range_anchor;
  bool focus_listing_after_load = false;
  std::vector<PlaceControl> place_controls;
  size_t history_index = 0;
  bool multiple = false, moving = false, restoring = false;
  std::string rename_path, properties_path, activation_token, cut_payload;
  std::string hyprctl;
  enum class Form { Create, Rename, Location, Filter, Template };
  Form editing = Form::Create;
  plainroot_storage_client *storage{};
  guint storage_source{};

  ~Browser() {
    if (storage_source) g_source_remove(storage_source);
    if (storage) plainroot_storage_client_destroy_v1(storage);
    plainroot_toolkit_directory_watch_destroy_v1(watch);
    if (actions) plainroot_toolkit_file_actions_destroy_v1(actions);
    if (preview) plainroot_toolkit_file_preview_destroy_v1(preview);
    if (app_bar) plainroot_toolkit_app_bar_destroy(app_bar);
    if (pending)
      g_cancellable_cancel(pending);
    g_clear_object(&pending);
    cancel_template_task();
    g_clear_object(&folder);
  }

  void redraw() {
    if (window)
      plainroot_toolkit_window_request_redraw(window);
  }

  void load_header_icon() const {
    float surface[4]{};
    plainroot_ui_context_theme_color_v5(context, PLAINROOT_UI_COLOR_SURFACE_V3, surface);
    const bool dark = 0.2126F * surface[0] + 0.7152F * surface[1] +
                          0.0722F * surface[2] < 0.5F;
    const auto relative = std::filesystem::path("icons") /
        (dark ? "Plainroot-Dark" : "Plainroot-Light") /
        "48x48/apps/plainroot-filemanager.png";
    const auto load = [&](const char *directory) {
      plainroot_image *raw = nullptr;
      const auto path = std::filesystem::path(directory) / relative;
      if (plainroot_image_load_file_v1(path.c_str(), &raw, nullptr, 0) != PLAINROOT_IMAGE_RESULT_OK)
        return false;
      const std::unique_ptr<plainroot_image, decltype(&plainroot_image_destroy)> image(
          raw, plainroot_image_destroy);
      plainroot_image_data_v1 pixels{};
      pixels.struct_size = sizeof(pixels);
      if (plainroot_image_get_data_v1(image.get(), &pixels) != PLAINROOT_IMAGE_RESULT_OK)
        return false;
      const plainroot_toolkit_image_data_v1 data{
          sizeof(data), pixels.width, pixels.height, pixels.row_stride,
          pixels.rgba, pixels.byte_count};
      plainroot_render_image_id resource{};
      if (plainroot_toolkit_window_create_image_v1(window, &data, &resource, nullptr, 0) !=
          PLAINROOT_TOOLKIT_RESULT_OK)
        return false;
      return plainroot_toolkit_app_bar_set_brand_image_v1(
          app_bar, resource, pixels.width, pixels.height) == PLAINROOT_TOOLKIT_RESULT_OK;
    };
    if (load(g_get_user_data_dir())) return;
    for (auto directories = g_get_system_data_dirs(); *directories; ++directories)
      if (load(*directories)) return;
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

  Widget *icon_button(uint32_t icon, const char *label, plainroot_ui_button_activated_fn action) {
    auto *control = plainroot_ui_icon_button_create_v1(context, icon, label, std::strlen(label), 0, action, this);
    plainroot_ui_widget_set_tooltip_v1(control, label, std::strlen(label));
    return control;
  }

  Widget *toggle_icon(uint32_t icon, const char *label, bool checked, plainroot_ui_value_changed_fn action) {
    auto *control = plainroot_ui_toggle_icon_button_create_v1(
        context, icon, label, std::strlen(label), checked, 0, action, this);
    plainroot_ui_widget_set_tooltip_v1(control, label, std::strlen(label));
    return control;
  }

  Widget *place_button(uint32_t icon, const char *label, plainroot_ui_button_activated_fn action, void *data) {
    const auto length = std::strlen(label);
    auto *slot = plainroot_ui_box_create_v1(context, PLAINROOT_UI_AXIS_VERTICAL, 0, 0);
    auto *labeled = plainroot_ui_button_create_v1(context, label, length, 0, action, data);
    plainroot_ui_button_set_style_v1(labeled, PLAINROOT_UI_BUTTON_STYLE_TEXT);
    plainroot_ui_button_set_leading_icon_v1(labeled, icon);
    plainroot_ui_button_set_text_alignment_v1(labeled, PLAINROOT_UI_ALIGN_START);
    auto *center = plainroot_ui_alignment_create_v1(
        context, PLAINROOT_UI_ALIGN_CENTER, PLAINROOT_UI_ALIGN_CENTER, 0);
    auto *control = plainroot_ui_icon_button_create_v1(context, icon, label, length, 0, action, data);
    plainroot_ui_widget_set_tooltip_v1(control, label, length);
    add(center, control);
    add(slot, labeled);
    add(slot, center);
    place_controls.push_back({slot, labeled, center});
    update_place(place_controls.back());
    return slot;
  }

  void update_place(const PlaceControl &place) const {
    const bool rail = window_width < 900;
    plainroot_ui_widget_set_visible_v1(place.labeled, !rail);
    plainroot_ui_widget_set_visible_v1(place.icon, rail);
  }

  void add_directory_place(DirectoryPlaces &entries, const char *path,
                           const char *label, uint32_t icon) {
    auto place = std::make_unique<DirectoryPlace>();
    place->target.browser = this;
    place->target.file = g_file_new_for_path(path);
    const auto go = [](void *data, Widget *) {
      auto &target = *static_cast<Crumb *>(data);
      target.browser->visit(target.file);
    };
    place->menu = plainroot_ui_menu_item_create_v1(
        context, label, std::strlen(label), 0, go, &place->target);
    place->sidebar = place_button(icon, label, go, &place->target);
    add(places_menu, place->menu);
    add(sidebar, place->sidebar);
    entries.push_back(std::move(place));
  }

  void clear_directory_places(DirectoryPlaces &entries) {
    std::set<Widget *> sidebar_widgets;
    for (const auto &place : entries) sidebar_widgets.insert(place->sidebar);
    std::erase_if(place_controls, [&](const PlaceControl &place) {
      return sidebar_widgets.contains(place.slot);
    });
    for (const auto &place : entries) {
      plainroot_ui_widget_destroy_subtree_v1(place->sidebar);
      plainroot_ui_widget_destroy_subtree_v1(place->menu);
    }
    entries.clear();
  }

  void load_bookmarks() {
    using Bookmark = std::pair<std::string, std::string>;
    std::vector<Bookmark> bookmarks;
    if (!plainroot_toolkit_visit_gtk_bookmarks_v1(
        [](void *data, const char *, const char *label, const char *path) {
          if (path) static_cast<std::vector<Bookmark> *>(data)->emplace_back(path, label);
        }, &bookmarks))
      return;
    std::set<std::string> shown;
    for (const auto &place : standard_places) {
      g_autofree char *path = g_file_get_path(place->target.file);
      if (path) shown.emplace(path);
    }
    clear_directory_places(bookmark_places);
    for (const auto &[path, label] : bookmarks) {
      if (!shown.insert(path).second) continue;
      g_autofree char *basename = label.empty() ? g_filename_display_basename(path.c_str()) : nullptr;
      add_directory_place(bookmark_places, path.c_str(),
          basename ? basename : label.c_str(), PLAINROOT_UI_ICON_BOOKMARK);
    }
  }

  void update_preview_visibility() {
    const bool wide = window_width >= 960;
    const bool side_panel = wide && show_preview && selected && !preview_in_sheet;
    plainroot_ui_widget_set_visible_v1(preview_slot, side_panel);
    plainroot_ui_widget_set_visible_v1(preview_panel, side_panel ||
        (preview_in_sheet && selected));
    plainroot_ui_widget_set_enabled_v1(preview_button, selected != nullptr);
    if (preview_in_sheet && (!selected || wide) && window)
      (void)plainroot_toolkit_window_dismiss_sheet_v1(window);
  }

  void update_editor_layout() {
    uint8_t editing = 0;
    plainroot_ui_widget_get_visible_v1(form, &editing);
    const bool focus_editor = window_height < 410 && editing;
    plainroot_ui_widget_set_visible_v1(address, !focus_editor);
    plainroot_ui_widget_set_visible_v1(main_body, !focus_editor);
    plainroot_ui_widget_set_visible_v1(footer, !focus_editor);
  }

  void resize(float width, float height) {
    const bool preview_changed = (window_width >= 960) != (width >= 960);
    window_width = width;
    window_height = height;
    const bool compact = width < 600;
    const bool rail = width < 900;
    const bool compact_actions = width < 420;
    const float vertical_inset = height < 410 ? 0.0F : 12.0F;
    plainroot_ui_padding_set_insets_v1(padding, 12, vertical_inset, 12, vertical_inset);
    plainroot_ui_widget_set_visible_v1(places_viewport, !compact);
    plainroot_ui_widget_set_visible_v1(places_button, compact);
    plainroot_ui_widget_set_visible_v1(places_heading, !rail);
    plainroot_ui_widget_set_visible_v1(folder_heading, height >= 410);
    plainroot_ui_widget_set_visible_v1(new_button, !compact_actions);
    plainroot_ui_widget_set_visible_v1(open_button, !compact_actions);
    plainroot_ui_widget_set_visible_v1(new_menu_item, compact_actions);
    plainroot_ui_widget_set_visible_v1(open_menu_item, compact_actions);
    plainroot_ui_scroll_area_set_viewport_width_v1(places_viewport, rail ? 64 : 184);
    for (const auto &place : place_controls) update_place(place);
    if (!compact) plainroot_ui_menu_set_open_v1(places_menu, 0);
    update_editor_layout();
    if (preview_changed && selected && !preview_in_sheet) select(*selected, true);
    else update_preview_visibility();
  }

  void toggle_preview() {
    if (!selected) return;
    if (window_width >= 960) {
      show_preview = !show_preview;
      select(*selected, true);
      return;
    }
    if (!window || preview_in_sheet ||
        plainroot_ui_widget_remove_child_v1(preview_slot, preview_panel) != PLAINROOT_UI_RESULT_OK)
      return;
    preview_in_sheet = true;
    plainroot_ui_widget_set_visible_v1(close_preview, 1);
    select(*selected, true);
    const plainroot_toolkit_sheet_options_v1 options{
        sizeof(options), 1, 1, 0, 0,
        [](void *data, plainroot_toolkit_window *, plainroot_toolkit_sheet_dismiss_reason_v1) {
          auto &self = *static_cast<Browser *>(data);
          self.restore_preview();
        }, this};
    if (plainroot_toolkit_window_show_bottom_sheet_v1(window, preview_panel, &options) !=
        PLAINROOT_TOOLKIT_RESULT_OK)
      restore_preview();
  }

  void restore_preview() {
    preview_in_sheet = false;
    plainroot_ui_widget_set_visible_v1(close_preview, 0);
    add(preview_slot, preview_panel);
    if (preview && window_width < 960)
      plainroot_toolkit_file_preview_select_v1(preview, nullptr);
    update_preview_visibility();
  }

  void toggle_floating() {
    if (!window) return;
    const std::string request =
        "for _, window in pairs(hl.get_windows()) do if window.pid == " +
        std::to_string(getpid()) + " and window.class == 'org.plainroot.FileManager' then "
        "hl.dispatch(hl.dsp.window.float({action='toggle', window=window})); return end end";
    g_autoptr(GError) error = nullptr;
    g_autoptr(GSubprocess) command = g_subprocess_new(G_SUBPROCESS_FLAGS_STDOUT_SILENCE,
        &error, hyprctl.c_str(), "eval", request.c_str(), nullptr);
    if (!command) {
      message(error->message);
      return;
    }
    g_subprocess_wait_check_async(command, nullptr, [](GObject *object, GAsyncResult *result, gpointer data) {
      std::unique_ptr<std::weak_ptr<Browser>> owner(static_cast<std::weak_ptr<Browser> *>(data));
      g_autoptr(GError) error = nullptr;
      if (!g_subprocess_wait_check_finish(G_SUBPROCESS(object), result, &error))
        if (auto self = owner->lock()) self->message(error->message);
    }, new std::weak_ptr<Browser>(weak_from_this()));
  }

  bool create() {
    padding = plainroot_ui_padding_create_v1(context, 12, 12, 12, 12, 1);
    auto *page = plainroot_ui_box_create_v1(context, PLAINROOT_UI_AXIS_VERTICAL, 8, 1);
    const auto *title = tr("File Manager");
    plainroot_toolkit_app_bar_options_v2 header_options{};
    header_options.struct_size = sizeof(header_options);
    header_options.base = {sizeof(header_options.base), title,
                           static_cast<uint32_t>(strlen(title)), nullptr, 0};
    if (plainroot_toolkit_app_bar_create_v2(context, &header_options, &app_bar) !=
        PLAINROOT_TOOLKIT_RESULT_OK)
      return false;
    const auto *close_label = tr("Close File Manager");
    const plainroot_toolkit_app_bar_action_v2 close_action{
        sizeof(close_action), 1, PLAINROOT_UI_ICON_CLOSE, close_label,
        static_cast<uint32_t>(strlen(close_label)), 1,
        [](void *data, Widget *) {
          auto &self = *static_cast<Browser *>(data);
          if (self.window) plainroot_toolkit_window_request_close(self.window);
        }, this};
    if (plainroot_toolkit_app_bar_set_actions_v2(app_bar, nullptr, &close_action, 1) !=
        PLAINROOT_TOOLKIT_RESULT_OK)
      return false;
    address = plainroot_ui_adaptive_box_create_v1(
        context, PLAINROOT_UI_AXIS_VERTICAL, PLAINROOT_UI_AXIS_HORIZONTAL, 660, 4, 0);
    plainroot_ui_widget_set_surface_color_role_v1(address, PLAINROOT_UI_COLOR_SURFACE_CONTAINER_V3);
    plainroot_ui_widget_set_corner_radius_v1(address, 12);
    auto *navigation = plainroot_ui_box_create_v1(context, PLAINROOT_UI_AXIS_HORIZONTAL, 2, 0);
    auto *view_controls = plainroot_ui_wrap_create_v1(context, 2, 2, 0);
    up = icon_button(PLAINROOT_UI_ICON_ARROW_UP, tr("Up"), [](void *data, Widget *) {
      auto &self = *static_cast<Browser *>(data);
      g_autoptr(GFile) parent = g_file_get_parent(self.folder);
      if (parent) self.visit(parent);
    });
    new_button = icon_button(PLAINROOT_UI_ICON_CREATE_NEW_FOLDER, tr("New folder"), [](void *data, Widget *) {
      auto &self = *static_cast<Browser *>(data);
      self.edit(Form::Create);
    });
    places_button = icon_button(PLAINROOT_UI_ICON_START_PANEL, tr("Places"), [](void *data, Widget *) {
      auto &self = *static_cast<Browser *>(data);
      plainroot_ui_menu_set_open_v1(self.places_menu, 1);
      self.redraw();
    });
    places_menu = plainroot_ui_menu_create_v1(context, places_button, 0);
    plainroot_ui_menu_set_owner_v1(places_menu, padding);
    sidebar = plainroot_ui_box_create_v1(context, PLAINROOT_UI_AXIS_VERTICAL, 4, 0);
    places_viewport = plainroot_ui_vertical_scroll_area_create_v1(context, 184, 0, 0);
    plainroot_ui_widget_set_surface_color_role_v1(
        places_viewport, PLAINROOT_UI_COLOR_SURFACE_CONTAINER_LOW_V3);
    auto *places_padding = plainroot_ui_padding_create_v1(context, 8, 8, 8, 8, 0);
    places_heading = plainroot_ui_label_create_v1(context, tr("Places"), std::strlen(tr("Places")), PLAINROOT_UI_COLOR_ON_SURFACE_V3, 0);
    plainroot_ui_label_set_typography_v1(places_heading, PLAINROOT_UI_LABEL_TITLE_SMALL);
    add(sidebar, places_heading);
    add_directory_place(standard_places, g_get_home_dir(), tr("Home"), PLAINROOT_UI_ICON_HOME);
    add_directory_place(standard_places, "/", tr("File system"), PLAINROOT_UI_ICON_HARD_DRIVE);
    struct Place { GUserDirectory directory; const char *label; uint32_t icon; };
    const Place standard[] = {{G_USER_DIRECTORY_DESKTOP, tr("Desktop"), PLAINROOT_UI_ICON_DESKTOP_WINDOWS},
                              {G_USER_DIRECTORY_DOCUMENTS, tr("Documents"), PLAINROOT_UI_ICON_INSERT_DRIVE_FILE},
                              {G_USER_DIRECTORY_DOWNLOAD, tr("Downloads"), PLAINROOT_UI_ICON_DOWNLOAD},
                              {G_USER_DIRECTORY_MUSIC, tr("Music"), PLAINROOT_UI_ICON_MUSIC_NOTE},
                              {G_USER_DIRECTORY_PICTURES, tr("Pictures"), PLAINROOT_UI_ICON_IMAGE},
                              {G_USER_DIRECTORY_VIDEOS, tr("Videos"), PLAINROOT_UI_ICON_MOVIE}};
    for (const auto &place : standard) {
      const char *directory = g_get_user_special_dir(place.directory);
      if (!directory || !*directory || std::strcmp(directory, g_get_home_dir()) == 0) continue;
      add_directory_place(standard_places, directory, place.label, place.icon);
    }
    auto trash = [](void *data, Widget *) {
      g_autoptr(GFile) root = g_file_new_for_uri("trash:///");
      static_cast<Browser *>(data)->visit(root);
    };
    const auto *trash_label = tr("Trash");
    add(places_menu, plainroot_ui_menu_item_create_v1(context, trash_label, strlen(trash_label), 0, trash, this));
    add(sidebar, place_button(PLAINROOT_UI_ICON_DELETE, trash_label, trash, this));
    load_bookmarks();
    back = icon_button(PLAINROOT_UI_ICON_ARROW_BACK, tr("Back"), [](void *data, Widget *) { static_cast<Browser *>(data)->travel(-1); });
    forward = icon_button(PLAINROOT_UI_ICON_ARROW_FORWARD, tr("Forward"), [](void *data, Widget *) { static_cast<Browser *>(data)->travel(1); });
    auto *tools = icon_button(PLAINROOT_UI_ICON_MORE, tr("More"), [](void *data, Widget *) {
      auto &self = *static_cast<Browser *>(data);
      plainroot_ui_menu_set_open_v1(self.tools_menu, 1);
      self.redraw();
    });
    tools_menu = plainroot_ui_menu_create_v1(context, tools, 0);
    plainroot_ui_menu_set_owner_v1(tools_menu, padding);
    auto command = [&](const char *label, plainroot_ui_button_activated_fn callback) {
      auto *item = plainroot_ui_menu_item_create_v1(context, label, strlen(label), 0, callback, this);
      add(tools_menu, item);
      return item;
    };
    command(tr("Refresh"), [](void *p, Widget *) {
      auto &self = *static_cast<Browser *>(p);
      self.load_bookmarks();
      self.refresh_folder();
    });
    command(tr("Edit location"), [](void *p, Widget *) { static_cast<Browser *>(p)->edit(Form::Location); });
    new_menu_item = command(tr("New folder"),
        [](void *p, Widget *) { static_cast<Browser *>(p)->edit(Form::Create); });
    template_menu_item = command(tr("New from template"),
        [](void *p, Widget *) { static_cast<Browser *>(p)->open_templates(); });
    open_menu_item = command(tr("Open"),
        [](void *p, Widget *) { static_cast<Browser *>(p)->open_selected(); });
    rename_button = command(tr("Rename"), [](void *p, Widget *) { static_cast<Browser *>(p)->edit(Form::Rename); });
    copy_button = command(tr("Copy"), [](void *p, Widget *) { static_cast<Browser *>(p)->copy_selection(false); });
    cut_button = command(tr("Cut"), [](void *p, Widget *) { static_cast<Browser *>(p)->cut(); });
    move_button = command(tr("Move here"), [](void *p, Widget *) { static_cast<Browser *>(p)->move_next(); });
    restore_button = command(tr("Restore"), [](void *p, Widget *) { static_cast<Browser *>(p)->restore_selected(); });
    hyprctl = hyprland_controller();
    if (!hyprctl.empty())
      command(tr("Toggle floating mode"), [](void *p, Widget *) { static_cast<Browser *>(p)->toggle_floating(); });
    multi_button = toggle_icon(PLAINROOT_UI_ICON_CHECKLIST, tr("Select multiple"), false,
        [](void *p, Widget *control) {
          auto &self = *static_cast<Browser *>(p);
          uint32_t checked = 0;
          plainroot_ui_icon_button_get_checked_v1(control, &checked);
          if (self.multiple == (checked != 0)) return;
          self.multiple = checked != 0;
          self.marked.clear();
          if (self.selected) self.select(*self.selected);
        });
    auto *search = icon_button(PLAINROOT_UI_ICON_SEARCH, tr("Find in this folder"),
        [](void *data, Widget *) { static_cast<Browser *>(data)->edit(Form::Filter); });
    clear_filter = icon_button(PLAINROOT_UI_ICON_CLOSE, tr("Clear filter"), [](void *data, Widget *) {
      static_cast<Browser *>(data)->apply_filter("");
    });
    path_holder = plainroot_ui_horizontal_scroll_area_create_v1(context, 0, 1);
    plainroot_ui_scroll_area_set_keyboard_navigation_v1(path_holder, 1);
    path = plainroot_ui_box_create_v1(context, PLAINROOT_UI_AXIS_HORIZONTAL, 2, 0);
    add(path_holder, path);
    auto *location_label = tr("Location");
    plainroot_ui_widget_set_accessible_name_v1(path_holder, location_label, strlen(location_label));
    list_button = toggle_icon(PLAINROOT_UI_ICON_VIEW_LIST, tr("List"), true,
      [](void *data, Widget *) { static_cast<Browser *>(data)->set_grid(false); });
    grid_button = toggle_icon(PLAINROOT_UI_ICON_GRID_VIEW, tr("Grid"), false,
      [](void *data, Widget *) { static_cast<Browser *>(data)->set_grid(true); });
    hidden_button = toggle_icon(PLAINROOT_UI_ICON_VISIBILITY, tr("Show hidden"), false,
        [](void *data, Widget *control) {
          auto &self = *static_cast<Browser *>(data);
          uint32_t checked = 0;
          plainroot_ui_icon_button_get_checked_v1(control, &checked);
          if (self.show_hidden == (checked != 0)) return;
          self.show_hidden = checked != 0;
          if (self.folder) self.visit(self.folder);
        });
    plainroot_toolkit_file_action_labels_v1 action_labels{};
    action_labels.struct_size = sizeof(action_labels);
    action_labels.cut = tr("Cut");
    action_labels.rename = tr("Rename");
    action_labels.choose_default = tr("Set default application…");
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
        if (event == PLAINROOT_TOOLKIT_FILE_ACTION_CUT) self.cut();
        else if (event == PLAINROOT_TOOLKIT_FILE_ACTION_RENAME) self.edit(Form::Rename);
        else if (event == PLAINROOT_TOOLKIT_FILE_ACTION_OPEN) self.open_selected();
        else if (event == PLAINROOT_TOOLKIT_FILE_ACTION_CHANGED && path && self.folder) {
          g_autoptr(GFile) changed = g_file_new_for_path(path);
          if (g_file_equal(changed, self.folder)) self.refresh_folder();
        } else if (event == PLAINROOT_TOOLKIT_FILE_ACTION_ERROR && message) self.message(message);
        else if (event == PLAINROOT_TOOLKIT_FILE_ACTION_REDRAW) self.redraw();
      }, this);
    if (!actions) return false;
    plainroot_toolkit_file_actions_set_paste_handler_v1(actions, [](void *p, const char *dest, const char *uris) {
      auto &self = *static_cast<Browser *>(p);
      if (self.cut_paths.empty() || self.cut_payload != uris) return 0;
      if (!self.moving) self.move_next(dest);
      return 1;
    });
    actions_button = icon_button(PLAINROOT_UI_ICON_MORE, tr("File actions"), [](void *data, Widget *anchor) {
      static_cast<Browser *>(data)->show_actions(anchor);
    });
    open_button = icon_button(PLAINROOT_UI_ICON_FOLDER_OPEN, tr("Open"),
        [](void *data, Widget *) { static_cast<Browser *>(data)->open_selected(); });
    plainroot_ui_widget_set_enabled_v1(open_button, 0);
    preview = plainroot_toolkit_file_preview_create_v1(context, tr("File preview"), tr("Loading preview…"), tr("Preview unavailable"), tr("Preview truncated"), tr("Empty file"));
    if (!preview) return false;
    preview_slot = plainroot_ui_card_create_v1(context, PLAINROOT_UI_CARD_FILLED, 0);
    plainroot_ui_widget_set_minimum_size_v1(preview_slot, 288, 0);
    preview_panel = plainroot_ui_box_create_v1(context, PLAINROOT_UI_AXIS_VERTICAL, 8, 1);
    auto *preview_header = plainroot_ui_box_create_v1(context, PLAINROOT_UI_AXIS_HORIZONTAL, 4, 0);
    preview_heading = plainroot_ui_label_create_v1(context, tr("Preview"), std::strlen(tr("Preview")), PLAINROOT_UI_COLOR_ON_SURFACE_V3, 1);
    plainroot_ui_label_set_typography_v1(preview_heading, PLAINROOT_UI_LABEL_TITLE_MEDIUM);
    close_preview = icon_button(PLAINROOT_UI_ICON_CLOSE, tr("Close preview"), [](void *data, Widget *) {
      auto &self = *static_cast<Browser *>(data);
      plainroot_toolkit_window_dismiss_sheet_v1(self.window);
    });
    plainroot_ui_widget_set_visible_v1(close_preview, 0);
    auto *preview_scroll = plainroot_ui_vertical_scroll_area_create_v1(context, 0, 0, 1);
    plainroot_ui_scroll_area_set_keyboard_navigation_v1(preview_scroll, 1);
    auto *preview_details = plainroot_ui_box_create_v1(context, PLAINROOT_UI_AXIS_VERTICAL, 8, 0);
    add(preview_header, preview_heading);
    add(preview_header, close_preview);
    add(preview_panel, preview_header);
    add(preview_panel, preview_scroll);
    add(preview_scroll, preview_details);
    preview_content = plainroot_toolkit_file_preview_widget_v1(preview);
    add(preview_details, preview_content);
    auto info_row = [&](const char *title, Widget **value) {
      auto *line = plainroot_ui_box_create_v1(context, PLAINROOT_UI_AXIS_VERTICAL, 2, 0);
      auto *label = plainroot_ui_label_create_v1(context, title, std::strlen(title), PLAINROOT_UI_COLOR_ON_SURFACE_VARIANT_V3, 0);
      plainroot_ui_label_set_typography_v1(label, PLAINROOT_UI_LABEL_LABEL_MEDIUM);
      *value = plainroot_ui_label_create_v1(context, "", 0, PLAINROOT_UI_COLOR_ON_SURFACE_V3, 0);
      add(preview_details, line);
      add(line, label);
      add(line, *value);
      return line;
    };
    original_line = info_row(tr("Original location"), &original);
    deleted_line = info_row(tr("Deleted on"), &deleted);
    info_row(tr("Name"), &info_name);
    info_row(tr("Type"), &info_type);
    info_row(tr("Size"), &info_size);
    info_row(tr("Modified"), &info_modified);
    preview_button = icon_button(PLAINROOT_UI_ICON_END_PANEL, tr("Preview"),
        [](void *data, Widget *) { static_cast<Browser *>(data)->toggle_preview(); });
    form = plainroot_ui_adaptive_box_create_v1(context, PLAINROOT_UI_AXIS_VERTICAL,
                                               PLAINROOT_UI_AXIS_HORIZONTAL, 480, 8, 0);
    const char *hint = tr("Folder name");
    form_label = plainroot_ui_label_create_v1(
        context, hint, strlen(hint), PLAINROOT_UI_COLOR_ON_SURFACE_V3, 0);
    template_slot = plainroot_ui_box_create_v1(context, PLAINROOT_UI_AXIS_VERTICAL, 0, 1);
    name = plainroot_ui_text_field_create_v1(context, "", 0, "", 0,
                                              4096, 1, nullptr, nullptr);
    plainroot_ui_widget_set_accessible_name_v1(name, hint, std::strlen(hint));
    plainroot_ui_text_field_set_submit_callback_v1(name, create_folder, this);
    form_submit = button(tr("Create"), create_folder);
    plainroot_ui_button_set_style_v1(form_submit, PLAINROOT_UI_BUTTON_STYLE_FILLED);
    auto *cancel = button(tr("Cancel"), [](void *data, Widget *) {
      auto &self = *static_cast<Browser *>(data);
      self.close_form();
      self.redraw();
    });
    auto *form_actions = plainroot_ui_box_create_v1(context, PLAINROOT_UI_AXIS_HORIZONTAL, 8, 0);
    status = plainroot_ui_label_create_v1(context, "", 0, PLAINROOT_UI_COLOR_ON_SURFACE_V3, 0);
    scroll = plainroot_ui_vertical_scroll_area_create_v1(context, 0, 0, 1);
    plainroot_ui_widget_set_rubber_band_handler_v2(scroll, band_selected, this);
    listing = plainroot_ui_box_create_v1(context, PLAINROOT_UI_AXIS_VERTICAL, 0, 1);
    close_form();
    main_body = plainroot_ui_box_create_v1(context, PLAINROOT_UI_AXIS_HORIZONTAL, 12, 1);
    auto *content = plainroot_ui_box_create_v1(context, PLAINROOT_UI_AXIS_VERTICAL, 8, 1);
    auto *files = plainroot_ui_box_create_v1(context, PLAINROOT_UI_AXIS_HORIZONTAL, 12, 1);
    folder_heading = plainroot_ui_label_create_v1(context, "", 0, PLAINROOT_UI_COLOR_ON_SURFACE_V3, 0);
    plainroot_ui_label_set_typography_v1(folder_heading, PLAINROOT_UI_LABEL_HEADLINE_SMALL);
    footer = plainroot_ui_wrap_create_v1(context, 16, 4, 0);
    item_count = plainroot_ui_label_create_v1(context, "", 0, PLAINROOT_UI_COLOR_ON_SURFACE_VARIANT_V3, 0);
    selected_count = plainroot_ui_label_create_v1(context, "", 0, PLAINROOT_UI_COLOR_ON_SURFACE_VARIANT_V3, 0);
    const bool built = add(padding, page) &&
           add(page, plainroot_toolkit_app_bar_get_widget_v1(app_bar)) &&
           add(page, address) && add(address, navigation) && add(navigation, places_button) &&
           add(navigation, back) && add(navigation, forward) && add(navigation, up) &&
           add(navigation, search) && add(navigation, tools) && add(address, path_holder) &&
           add(page, form) && add(form, template_slot) && add(form, form_label) && add(form, name) &&
           add(form, form_actions) && add(form_actions, form_submit) && add(form_actions, cancel) &&
           add(page, status) && add(page, main_body) && add(main_body, places_viewport) &&
           add(places_viewport, places_padding) && add(places_padding, sidebar) &&
           add(main_body, content) &&
           add(content, folder_heading) && add(content, view_controls) &&
           add(view_controls, list_button) && add(view_controls, grid_button) &&
           add(view_controls, hidden_button) && add(view_controls, multi_button) &&
           add(view_controls, new_button) && add(view_controls, preview_button) &&
           add(view_controls, open_button) && add(view_controls, actions_button) &&
           add(view_controls, clear_filter) &&
           add(content, files) && add(files, scroll) && add(scroll, listing) &&
           add(files, preview_slot) && add(preview_slot, preview_panel) &&
           add(page, footer) && add(footer, item_count) && add(footer, selected_count) &&
           plainroot_ui_context_set_root_v1(context, padding) == PLAINROOT_UI_RESULT_OK;
    if (built) {
      resize(window_width, window_height);
      controls();
    }
    return built;
  }

  bool in_trash() const { return folder && g_file_has_uri_scheme(folder, "trash"); }

  void controls() {
    plainroot_ui_widget_set_enabled_v1(rename_button, selected && marked.size() == 1 && !in_trash());
    plainroot_ui_widget_set_enabled_v1(copy_button, !marked.empty() && !in_trash());
    plainroot_ui_widget_set_enabled_v1(cut_button, !marked.empty() && !in_trash() && !moving);
    plainroot_ui_widget_set_enabled_v1(move_button, !cut_paths.empty() && !in_trash() && !moving);
    plainroot_ui_widget_set_enabled_v1(restore_button, selected && in_trash() && !restoring);
    plainroot_ui_widget_set_enabled_v1(new_button, !in_trash());
    plainroot_ui_widget_set_enabled_v1(open_button, selected && !in_trash());
    plainroot_ui_widget_set_enabled_v1(new_menu_item, !in_trash());
    plainroot_ui_widget_set_enabled_v1(template_menu_item, folder && g_file_is_native(folder));
    plainroot_ui_widget_set_enabled_v1(open_menu_item, selected && !in_trash());
    plainroot_ui_widget_set_enabled_v1(actions_button, !in_trash() && marked.size() <= 1);
    plainroot_ui_widget_set_visible_v1(clear_filter, !filter.empty());
    update_preview_visibility();
    const auto count = rows.size();
    const auto selected_items = marked.size();
    g_autofree char *items = g_strdup_printf(
        tr_count("%zu item", "%zu items", count), count);
    g_autofree char *selection = g_strdup_printf(
        tr_count("%zu selected item", "%zu selected items", selected_items), selected_items);
    plainroot_ui_widget_set_text_v1(item_count, items, strlen(items));
    plainroot_ui_widget_set_text_v1(selected_count, selection, strlen(selection));
    plainroot_ui_widget_set_visible_v1(item_count, !pending || !rows.empty());
    plainroot_ui_widget_set_visible_v1(selected_count, selected_items > 0);
    redraw();
  }

  void connect_storage() {
    if (plainroot_storage_client_create_v1(nullptr, &storage, nullptr) != PLAINROOT_STORAGE_OK) return;
    storage_source = g_unix_fd_add(plainroot_storage_client_notification_fd_v1(storage), G_IO_IN,
      [](gint, GIOCondition condition, gpointer data) -> gboolean {
        auto &self = *static_cast<Browser *>(data);
        if (condition & (G_IO_HUP | G_IO_NVAL | G_IO_ERR)) { self.storage_source = 0; return G_SOURCE_REMOVE; }
        plainroot_storage_client_dispatch_v1(self.storage, [](const auto *snapshot, uint32_t, void *p) {
          auto &browser = *static_cast<Browser *>(p);
          std::set<std::string> paths;
          for (size_t i = 0; i < plainroot_storage_client_snapshot_mount_count_v1(snapshot); ++i) {
            plainroot_storage_mount_v1 mount{};
            mount.struct_size = sizeof(mount);
            if (plainroot_storage_client_snapshot_get_mount_v1(snapshot, i, &mount) == PLAINROOT_STORAGE_OK &&
                mount.source.size && mount.target.size) paths.emplace(mount.target.data, mount.target.size);
          }
          browser.update_drives(paths);
        }, data, nullptr, nullptr);
        return G_SOURCE_CONTINUE;
      }, this);
  }

  void update_drives(const std::set<std::string> &paths) {
    clear_directory_places(drive_places);
    mounts.assign(paths.begin(), paths.end());
    for (const auto &target : mounts) {
      if (target == "/") continue;
      g_autofree char *label = g_filename_display_name(target.c_str());
      add_directory_place(drive_places, target.c_str(), label, PLAINROOT_UI_ICON_HARD_DRIVE);
    }
    if (in_trash()) refresh_folder();
    redraw();
  }

  void shortcuts() {
    plainroot_toolkit_shortcut_v1 keys[] = {
      {sizeof(keys[0]), "previous-directory", nullptr, PLAINROOT_TOOLKIT_KEY_BACKSPACE, 0, 0, nullptr, this},
      {sizeof(keys[0]), "back", nullptr, PLAINROOT_TOOLKIT_KEY_LEFT, PLAINROOT_TOOLKIT_SHORTCUT_ALT, 0, nullptr, this},
      {sizeof(keys[0]), "forward", nullptr, PLAINROOT_TOOLKIT_KEY_RIGHT, PLAINROOT_TOOLKIT_SHORTCUT_ALT, 0, nullptr, this},
      {sizeof(keys[0]), "location", nullptr, 'l', PLAINROOT_TOOLKIT_SHORTCUT_CONTROL, 0, nullptr, this},
      {sizeof(keys[0]), "filter", nullptr, 'f', PLAINROOT_TOOLKIT_SHORTCUT_CONTROL, 0, nullptr, this},
      {sizeof(keys[0]), "rename", nullptr, PLAINROOT_TOOLKIT_KEY_F2, 0, 0, nullptr, this},
      {sizeof(keys[0]), "copy", nullptr, 'c', PLAINROOT_TOOLKIT_SHORTCUT_CONTROL, 0, nullptr, this},
      {sizeof(keys[0]), "cut", nullptr, 'x', PLAINROOT_TOOLKIT_SHORTCUT_CONTROL, 0, nullptr, this},
      {sizeof(keys[0]), "paste", nullptr, 'v', PLAINROOT_TOOLKIT_SHORTCUT_CONTROL, 0, nullptr, this}
    };
    for (auto &key : keys) key.callback = [](void *p, auto *, auto *, const char *id) {
      auto &self = *static_cast<Browser *>(p);
      if (!strcmp(id, "previous-directory")) self.go_back();
      else if (!strcmp(id, "back")) self.travel(-1);
      else if (!strcmp(id, "forward")) self.travel(1);
      else if (!strcmp(id, "location")) self.edit(Form::Location);
      else if (!strcmp(id, "filter")) self.edit(Form::Filter);
      else if (!strcmp(id, "rename")) self.edit(Form::Rename);
      else if (!strcmp(id, "cut")) self.cut();
      else if (!strcmp(id, "copy")) self.copy_selection(false);
      else if (self.folder && !self.in_trash()) {
        g_autofree char *path = g_file_get_path(self.folder);
        plainroot_toolkit_file_actions_paste_v1(self.actions, path);
      }
    };
    uint8_t visible = 0;
    plainroot_ui_widget_get_visible_v1(form, &visible);
    if (window) plainroot_toolkit_window_set_shortcuts_v1(window, keys,
        visible ? std::size(keys) - 3 : std::size(keys));
  }

  void go_back() {
    if (!folder) return;
    focus_listing_after_load = true;
    if (history_index > 0) travel(-1);
    else {
      g_autoptr(GFile) parent = g_file_get_parent(folder);
      if (parent) visit(parent);
      else focus_listing_after_load = false;
    }
  }

  void travel(int step) {
    if ((step < 0 && !history_index) || (step > 0 && history_index + 1 >= history.size())) return;
    history_index = step < 0 ? history_index - 1 : history_index + 1;
    g_autoptr(GFile) target = g_file_new_for_uri(history[history_index].c_str());
    visit(target, false);
  }

  void edit(Form mode) {
    if (!folder || (mode == Form::Rename && (!selected || marked.size() != 1)) ||
        ((mode == Form::Create || mode == Form::Rename) && in_trash())) return;
    cancel_template_task();
    if (template_choice) plainroot_ui_dropdown_set_open_v1(template_choice, 0);
    plainroot_ui_widget_set_visible_v1(template_slot, mode == Form::Template);
    plainroot_ui_widget_set_enabled_v1(form_submit, 1);
    editing = mode;
    const char *title = tr("Folder name");
    const char *submit = tr("Create");
    const char *value = "";
    g_autofree char *location = g_file_get_parse_name(folder);
    if (mode == Form::Location) {
      title = tr("Location");
      submit = tr("Open");
      value = location;
    } else if (mode == Form::Filter) {
      title = tr("Find in this folder");
      submit = tr("Filter");
      value = filter.c_str();
    } else if (mode == Form::Template) {
      title = tr("File name");
      value = file_templates.front().label.c_str();
    } else if (mode == Form::Rename) {
      title = tr("Rename");
      submit = title;
      value = selected->entry.display_name.c_str();
      g_autoptr(GFile) source = g_file_get_child(folder, selected->entry.name.c_str());
      g_autofree char *native = g_file_get_path(source);
      rename_path = native;
    }
    plainroot_ui_widget_set_text_v1(form_submit, submit, strlen(submit));
    plainroot_ui_widget_set_accessible_name_v1(name, title, strlen(title));
    plainroot_ui_widget_set_text_v1(form_label, title, strlen(title));
    plainroot_ui_widget_set_text_v1(name, value, strlen(value));
    plainroot_ui_widget_set_visible_v1(form, 1);
    update_editor_layout();
    if (window) shortcuts();
    plainroot_ui_widget_accessibility_perform_action_v1(
        mode == Form::Template ? template_choice : name, PLAINROOT_UI_ACCESSIBILITY_ACTION_FOCUS);
    redraw();
  }

  void cut() { copy_selection(true); }

  void copy_selection(bool move) {
    if (in_trash() || moving || marked.empty()) return;
    std::vector<std::string> paths;
    std::string payload;
    if (move) {
      // A URI-list comment identifies this Cut even if another app copies the same paths.
      g_autofree char *id = g_uuid_string_random();
      payload = std::string("# ") + id + "\r\n";
    }
    for (const auto &name : marked) {
      g_autoptr(GFile) child = g_file_get_child(folder, name.c_str());
      g_autofree char *path = g_file_get_path(child);
      g_autofree char *uri = g_file_get_uri(child);
      if (!path) continue;
      paths.emplace_back(path);
      payload += std::string(uri) + "\r\n";
    }
    char error[512]{};
    if (application && plainroot_toolkit_application_set_clipboard_uri_list_v1(application,
        payload.data(), payload.size(), error, sizeof(error)) != PLAINROOT_TOOLKIT_RESULT_OK) {
      message(error);
      if (!move) return;
      // The explicit Move here action also works when the compositor has no clipboard seat.
      payload.clear();
    }
    cut_payload = move ? payload : "";
    cut_paths = move ? std::move(paths) : std::vector<std::string>{};
    controls();
  }

  void move_next(const std::string &destination = {}) {
    if (cut_paths.empty() || (destination.empty() && (moving || in_trash()))) return;
    g_autofree char *cwd = g_file_get_path(folder);
    const auto dest = destination.empty() ? std::string(cwd) : destination;
    g_autoptr(GFile) source = g_file_new_for_path(cut_paths.back().c_str());
    g_autofree char *base = g_file_get_basename(source);
    g_autoptr(GFile) target = g_file_new_build_filename(dest.c_str(), base, nullptr);
    moving = true;
    controls();
    using Move = std::pair<std::weak_ptr<Browser>, std::string>;
    g_file_move_async(source, target, G_FILE_COPY_NOFOLLOW_SYMLINKS, G_PRIORITY_DEFAULT,
        nullptr, nullptr, nullptr, [](GObject *file, GAsyncResult *res, gpointer p) {
          std::unique_ptr<Move> state(static_cast<Move *>(p));
          g_autoptr(GError) error = nullptr;
          const bool ok = g_file_move_finish(G_FILE(file), res, &error);
          if (auto self = state->first.lock()) {
            self->moving = false;
            if (ok) {
              self->cut_paths.pop_back();
              self->move_next(state->second);
            } else self->message(error->message);
            self->controls();
          }
        }, new Move(weak_from_this(), dest));
  }

  void restore_selected() {
    if (!in_trash() || !selected || restoring) return;
    restoring = true;
    controls();
    g_autoptr(GTask) task = g_task_new(nullptr, nullptr, [](GObject *, GAsyncResult *result, gpointer data) {
      std::unique_ptr<std::weak_ptr<Browser>> owner(static_cast<std::weak_ptr<Browser> *>(data));
      g_autoptr(GError) error = nullptr;
      const bool ok = g_task_propagate_boolean(G_TASK(result), &error);
      if (auto self = owner->lock()) {
        self->restoring = false;
        self->controls();
        if (!ok) self->message(error->message);
        else if (self->in_trash()) self->refresh_folder();
      }
    }, new std::weak_ptr<Browser>(weak_from_this()));
    g_task_set_task_data(task, new files::Entry(selected->entry),
        [](gpointer p) { delete static_cast<files::Entry *>(p); });
    g_task_run_in_thread(task, [](GTask *task, gpointer, gpointer data, GCancellable *) {
      GError *error = nullptr;
      if (files::restore(*static_cast<const files::Entry *>(data), &error)) g_task_return_boolean(task, true);
      else g_task_return_error(task, error);
    });
  }

  void close_form() {
    cancel_template_task();
    if (template_choice) plainroot_ui_dropdown_set_open_v1(template_choice, 0);
    plainroot_ui_widget_set_visible_v1(form, 0);
    if (main_body) update_editor_layout();
    if (window) shortcuts();
    plainroot_ui_widget_set_text_v1(name, "", 0);
  }

  void cancel_template_task() {
    if (template_task) g_cancellable_cancel(template_task);
    g_clear_object(&template_task);
  }

  const files::FileTemplate *selected_template() const {
    int32_t value = 0;
    uint32_t set = 0;
    if (plainroot_ui_dropdown_get_value_v1(template_choice, &value, &set) != PLAINROOT_UI_RESULT_OK ||
        !set || value < 0 || static_cast<size_t>(value) >= file_templates.size()) return nullptr;
    return &file_templates[value];
  }

  void open_templates() {
    if (!folder || !g_file_is_native(folder)) return;
    close_form();
    template_task = g_cancellable_new();
    g_autoptr(GTask) task = g_task_new(nullptr, template_task, [](GObject *, GAsyncResult *result, gpointer data) {
      std::unique_ptr<std::weak_ptr<Browser>> weak(static_cast<std::weak_ptr<Browser> *>(data));
      auto self = weak->lock();
      auto *task = G_TASK(result);
      if (!self || self->template_task != g_task_get_cancellable(task)) return;
      g_clear_object(&self->template_task);
      std::unique_ptr<std::vector<files::FileTemplate>> found(
          static_cast<std::vector<files::FileTemplate> *>(g_task_propagate_pointer(task, nullptr)));
      if (!found || found->empty()) {
        self->message(tr("No file templates are available."));
        return;
      }
      self->show_templates(std::move(*found));
    }, new std::weak_ptr<Browser>(weak_from_this()));
    g_task_run_in_thread(task, [](GTask *task, gpointer, gpointer, GCancellable *cancel) {
      g_task_return_pointer(task, new std::vector<files::FileTemplate>(files::list_templates(cancel)),
          [](gpointer list) { delete static_cast<std::vector<files::FileTemplate> *>(list); });
    });
  }

  void show_templates(std::vector<files::FileTemplate> found) {
    if (template_choice) {
      plainroot_ui_widget_remove_child_v1(template_slot, template_choice);
      plainroot_ui_widget_destroy_subtree_v1(template_choice);
    }
    file_templates = std::move(found);
    const auto *label = tr("Template");
    template_choice = plainroot_ui_dropdown_create_v1(context, label, strlen(label), 1,
        [](void *data, Widget *) {
          auto &self = *static_cast<Browser *>(data);
          if (const auto *source = self.selected_template())
            plainroot_ui_widget_set_text_v1(self.name, source->label.c_str(), source->label.size());
        }, this);
    plainroot_ui_widget_set_accessible_name_v1(template_choice, label, strlen(label));
    add(template_slot, template_choice);
    for (size_t index = 0; index < file_templates.size(); ++index) {
      const auto &option = file_templates[index].label;
      add(template_choice, plainroot_ui_list_box_option_create_v1(
          context, option.c_str(), option.size(), static_cast<int32_t>(index), 0));
    }
    plainroot_ui_dropdown_set_value_v1(template_choice, 0);
    message("");
    edit(Form::Template);
  }

  void create_from_template(const std::string &value) {
    if (template_task) return;
    if (!files::valid_folder_name(value)) {
      message(tr("Enter a single file name."));
      return;
    }
    const auto *source = selected_template();
    if (!source) return;
    g_autoptr(GFile) target = g_file_get_child_for_display_name(folder, value.c_str(), nullptr);
    if (!target) {
      message(tr("Enter a single file name."));
      return;
    }
    plainroot_ui_widget_set_enabled_v1(form_submit, 0);
    redraw();
    template_task = g_cancellable_new();
    g_autoptr(GTask) task = g_task_new(target, template_task, [](GObject *target, GAsyncResult *result, gpointer data) {
      std::unique_ptr<std::weak_ptr<Browser>> weak(static_cast<std::weak_ptr<Browser> *>(data));
      auto self = weak->lock();
      auto *task = G_TASK(result);
      if (!self || self->template_task != g_task_get_cancellable(task)) return;
      g_clear_object(&self->template_task);
      switch (static_cast<files::TemplateCopy>(g_task_propagate_int(task, nullptr))) {
        case files::TemplateCopy::Created: {
          self->close_form();
          g_autofree char *name = g_file_get_basename(G_FILE(target));
          self->reveal_names = {name};
          self->refresh_folder();
          return;
        }
        case files::TemplateCopy::Unavailable: self->message(tr("The template is no longer available.")); break;
        case files::TemplateCopy::Exists: self->message(tr("A file with that name already exists.")); break;
        default: self->message(tr("Could not create the file from the template.")); break;
      }
      plainroot_ui_widget_set_enabled_v1(self->form_submit, 1);
      self->redraw();
    }, new std::weak_ptr<Browser>(weak_from_this()));
    g_task_set_task_data(task, new files::FileTemplate(*source),
        [](gpointer item) { delete static_cast<files::FileTemplate *>(item); });
    g_task_run_in_thread(task, [](GTask *task, gpointer file, gpointer source, GCancellable *cancel) {
      const auto result = files::copy_template(*static_cast<const files::FileTemplate *>(source), G_FILE(file), cancel);
      g_task_return_int(task, static_cast<int>(result));
    });
  }

  void apply_filter(std::string value) {
    close_form();
    if (folder && value != filter) {
      filter = std::move(value);
      visit(folder);
    }
    redraw();
  }

  static void create_folder(void *data, Widget *) {
    auto &self = *static_cast<Browser *>(data);
    const char *text = nullptr;
    uint32_t length = 0;
    plainroot_ui_text_field_get_text_v1(self.name, &text, &length);
    std::string value(text ? text : "", length);
    if (self.editing == Form::Template) {
      self.create_from_template(value);
      return;
    }
    if (self.editing == Form::Filter) {
      self.apply_filter(std::move(value));
      return;
    }
    if (self.editing == Form::Location) {
      if (value.empty()) return;
      g_autoptr(GFile) target = g_file_parse_name(value.c_str());
      if (!g_file_is_native(target) && !g_file_has_uri_scheme(target, "trash")) {
        self.message(g_strerror(ENOTSUP));
        return;
      }
      self.visit(target);
      return;
    }
    if (!files::valid_folder_name(value)) {
      self.message(tr("Enter a single folder name."));
      return;
    }
    if (self.editing == Form::Rename) {
      g_autoptr(GFile) source = g_file_new_for_path(self.rename_path.c_str());
      g_file_set_display_name_async(source, value.c_str(), G_PRIORITY_DEFAULT, nullptr,
          [](GObject *file, GAsyncResult *res, gpointer p) {
            std::unique_ptr<std::weak_ptr<Browser>> weak(static_cast<std::weak_ptr<Browser> *>(p));
            g_autoptr(GError) error = nullptr;
            g_autoptr(GFile) renamed = g_file_set_display_name_finish(G_FILE(file), res, &error);
            if (auto self = weak->lock()) {
              if (!renamed) self->message(error->message);
              else {
                g_autoptr(GFile) parent = g_file_get_parent(renamed);
                if (g_file_equal(parent, self->folder)) {
                  g_autofree char *base = g_file_get_basename(renamed);
                  self->reveal_names = {base};
                  self->refresh_folder();
                }
              }
            }
          }, new std::weak_ptr<Browser>(self.weak_from_this()));
      self.close_form();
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

  void visit(GFile *target, bool record = true) {
    const bool changed_folder = !folder || !g_file_equal(target, folder);
    if (changed_folder) filter.clear();
    if (record && changed_folder) {
      if (!history.empty()) history.resize(history_index + 1);
      g_autofree char *uri = g_file_get_uri(target);
      history.emplace_back(uri);
      history_index = history.size() - 1;
    }
    plainroot_ui_widget_set_enabled_v1(back, history_index > 0);
    plainroot_ui_widget_set_enabled_v1(forward, history_index + 1 < history.size());
    marked.clear();
    range_anchor.clear();
    reveal_names.clear();
    properties_path.clear();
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
    plainroot_toolkit_file_preview_select_v1(preview, nullptr);
    plainroot_ui_widget_remove_child_v1(path_holder, path);
    plainroot_ui_widget_destroy_subtree_v1(path);
    crumbs.clear();
    path = plainroot_ui_box_create_v1(context, PLAINROOT_UI_AXIS_HORIZONTAL, 2, 0);
    add(path_holder, path);
    std::vector<GFile *> ancestors;
    for (GFile *part = G_FILE(g_object_ref(folder)); part;) {
      ancestors.push_back(part);
      part = g_file_get_parent(part);
    }
    g_autoptr(GFile) home = g_file_new_for_path(g_get_home_dir());
    for (auto it = ancestors.rbegin(); it != ancestors.rend(); ++it) {
      if (it != ancestors.rbegin()) {
        auto *separator = plainroot_ui_label_create_v1(context, "/", 1, PLAINROOT_UI_COLOR_ON_SURFACE_V3, 0);
        add(path, separator);
      }
      auto crumb = std::make_unique<Crumb>();
      crumb->browser = this; crumb->file = *it;
      g_autofree char *basename = g_file_get_basename(*it);
      g_autofree char *label = basename ? g_filename_display_name(basename) : nullptr;
      const char *text = in_trash() ? tr("Trash") : g_file_equal(*it, home) ? tr("Home")
                                                                          : label ? label : "/";
      if (g_file_equal(*it, folder))
        plainroot_ui_widget_set_text_v1(folder_heading, text, strlen(text));
      auto *control = plainroot_ui_button_create_v1(context, text, std::strlen(text), 0,
        [](void *data, Widget *) { auto *c = static_cast<Crumb *>(data); c->browser->visit(c->file); }, crumb.get());
      plainroot_ui_button_set_style_v1(control, PLAINROOT_UI_BUTTON_STYLE_TEXT);
      add(path, control);
      crumbs.push_back(std::move(crumb));
    }
    // Layout clamps this offset to the trailing end after measuring the new crumbs.
    plainroot_ui_scroll_area_set_offset_v1(path_holder, std::numeric_limits<float>::max(), 0);
    g_autoptr(GFile) parent = g_file_get_parent(folder);
    plainroot_ui_widget_set_enabled_v1(up, parent != nullptr);
    plainroot_toolkit_tile_images_clear_v1(tiles);
    plainroot_ui_widget_set_rubber_band_handler_v2(scroll, band_selected, this);
    plainroot_ui_widget_remove_child_v1(scroll, listing);
    plainroot_ui_widget_destroy_subtree_v1(listing);
    rows.clear();
    controls();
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
    if (!folder) return;
    if (pending) { refresh_again = true; return; }
    pending = g_cancellable_new();
    load_entries();
  }

  void load_entries() {
    g_autoptr(GTask) task = g_task_new(folder, pending, loaded,
                                        new std::weak_ptr<Browser>(weak_from_this()));
    struct Load {
      bool show_hidden;
      std::vector<std::string> mounts;
      std::string filter;
    };
    g_task_set_task_data(task, new Load{show_hidden, in_trash() ? mounts : std::vector<std::string>{}, filter},
                         [](gpointer p) { delete static_cast<Load *>(p); });
    g_task_run_in_thread(task, [](GTask *job, gpointer source, gpointer task_data, GCancellable *cancel) {
      auto entries = std::make_unique<std::vector<files::Entry>>();
      GError *error = nullptr;
      const auto &load = *static_cast<Load *>(task_data);
      bool ok = g_file_has_uri_scheme(G_FILE(source), "trash")
          ? files::list_trash(load.mounts, cancel, *entries, &error)
          : files::list_directory(G_FILE(source), cancel, *entries, &error, load.show_hidden);
      if (!ok) {
        g_task_return_error(job, error);
        return;
      }
      if (!load.filter.empty()) {
        g_autofree char *query = g_utf8_casefold(load.filter.c_str(), -1);
        std::erase_if(*entries, [&](const files::Entry &entry) {
          g_autofree char *name = g_utf8_casefold(entry.display_name.c_str(), -1);
          return !strstr(name, query);
        });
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
      self->focus_listing_after_load = false;
      self->show_entries(empty);
      self->message(error->message);
    } else {
      if (!self->watch) {
        self->start_directory_watch();
        if (self->watch) self->refresh_again = true;
      }
      const bool unchanged = !entries->empty() && std::equal(self->rows.begin(), self->rows.end(),
          entries->begin(), entries->end(), [](const Row &row, const auto &entry) { return row.entry == entry; });
      if (!unchanged) self->show_entries(*entries);
      else {
        plainroot_toolkit_tile_images_invalidate_v1(self->tiles);
        if (self->selected) self->select(*self->selected, true);
      }
      if (self->focus_listing_after_load) {
        self->focus_listing_after_load = false;
        if (!self->rows.empty())
          plainroot_ui_widget_accessibility_perform_action_v1(self->rows.front().control,
              PLAINROOT_UI_ACCESSIBILITY_ACTION_FOCUS);
      }
      if (!self->reveal_names.empty()) {
        self->marked.clear();
        for (auto &row : self->rows) if (self->reveal_names.contains(row.entry.name)) self->select(row, true);
        self->reveal_names.clear();
      }
      if (!self->properties_path.empty()) {
        plainroot_toolkit_file_actions_properties_v1(self->actions, self->properties_path.c_str());
        self->properties_path.clear();
      }
    }
    if (self->refresh_again) {
      self->refresh_again = false;
      self->refresh_folder();
    }
  }

  void show_entries(std::vector<files::Entry> &entries) {
    float offset_x = 0, offset_y = 0;
    plainroot_ui_scroll_area_get_offset_v1(scroll, &offset_x, &offset_y);
    const std::string selected_name = selected ? selected->entry.name : std::string();
    selected = nullptr;
    plainroot_toolkit_file_actions_close_v1(actions);
    plainroot_toolkit_tile_images_clear_v1(tiles);
    plainroot_ui_widget_set_rubber_band_handler_v2(scroll, band_selected, this);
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
      plainroot_ui_widget_set_click_handler_v2(row.control,
          [](void *data, Widget *, uint32_t mods, uint32_t count) {
            auto &row = *static_cast<Row *>(data);
            auto &self = *row.browser;
            if (count == 2) {
              self.select(row);
              self.open_selected();
            } else {
              self.select_with_modifiers(row, mods, self.multiple);
            }
          }, &row);
      plainroot_ui_widget_set_input_callbacks_v1(row.control, entry_key, nullptr, nullptr, &row);
      plainroot_ui_widget_set_context_menu_handler_v1(row.control,
          [](void *data, Widget *anchor) {
            auto &row = *static_cast<Row *>(data);
            row.browser->range_anchor = row.entry.name;
            row.browser->select(row);
            row.browser->show_actions(anchor);
          }, &row);
      add(listing, row.control);
      g_autoptr(GFile) source = in_trash() ? g_file_new_for_path(row.entry.name.c_str())
                                           : g_file_get_child(folder, row.entry.name.c_str());
      g_autofree char *native = g_file_get_path(source);
      plainroot_toolkit_tile_images_add_v1(tiles, row.control, native,
          row.entry.directory ? "inode/directory" : row.entry.content_type.c_str(), grid);
    }
    std::set<std::string> surviving;
    for (auto &row : rows) if (marked.contains(row.entry.name)) {
      surviving.insert(row.entry.name);
      plainroot_ui_selection_tile_set_selected_v1(row.control, true);
    }
    marked.swap(surviving);
    if (!selected_name.empty()) {
      const auto found = std::find_if(rows.begin(), rows.end(), [&](const Row &row) {
        return row.entry.name == selected_name;
      });
      if (found != rows.end()) select(*found, true);
      else if (!marked.empty()) select(*std::find_if(rows.begin(), rows.end(), [&](auto &row) { return marked.contains(row.entry.name); }), true);
      else {
        plainroot_ui_widget_set_enabled_v1(open_button, 0);
        plainroot_toolkit_file_preview_select_v1(preview, nullptr);
      }
    }
    plainroot_ui_scroll_area_set_offset_v1(scroll, offset_x, offset_y);
    controls();
    message(entries.empty()
                ? (filter.empty() ? tr("This folder is empty.") : tr("No matching files."))
                : "");
  }

  void set_grid(bool enabled) {
    if (updating_view_controls) return;
    updating_view_controls = true;
    plainroot_ui_icon_button_set_checked_v1(list_button, !enabled);
    plainroot_ui_icon_button_set_checked_v1(grid_button, enabled);
    updating_view_controls = false;
    if (grid == enabled) return;
    grid = enabled;
    std::vector<files::Entry> entries;
    for (const auto &row : rows) entries.push_back(row.entry);
    show_entries(entries);
  }

  void select(Row &row, bool extend = false) {
    if (!extend) marked.clear();
    marked.insert(row.entry.name);
    Browser &self = *this;
    for (auto &item : self.rows) plainroot_ui_selection_tile_set_selected_v1(item.control, marked.contains(item.entry.name));
    self.selected = &row;
    controls();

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
    plainroot_ui_widget_set_visible_v1(original_line, in_trash());
    plainroot_ui_widget_set_visible_v1(deleted_line, in_trash());
    g_autofree char *display = g_filename_display_name(row.entry.original_path.c_str());
    set_info(original, display);
    set_info(deleted, row.entry.deletion_date.c_str());
    g_autoptr(GFile) target = in_trash() ? g_file_new_for_path(row.entry.name.c_str()) :
                                          g_file_get_child(self.folder, row.entry.name.c_str());
    const bool preview_active = (window_width >= 960 && show_preview) || preview_in_sheet;
    g_autofree char *native = row.entry.directory || !preview_active ? nullptr : g_file_get_path(target);
    plainroot_toolkit_file_preview_select_v1(self.preview, native);
    self.redraw();
  }

  static void band_selected(void *data, Widget *, uint32_t phase,
                            const plainroot_ui_rect_v1 *bounds, uint32_t mods) {
    auto &self = *static_cast<Browser *>(data);
    const bool additive = mods & PLAINROOT_UI_MODIFIER_CONTROL;
    if (phase != PLAINROOT_UI_RUBBER_BAND_COMMIT) {
      for (auto &row : self.rows) {
        const bool inside = bounds && plainroot::toolkit::browser_band_hits(*bounds, row.control);
        const bool keep = (!bounds || additive) && self.marked.contains(row.entry.name);
        plainroot_ui_selection_tile_set_selected_v1(row.control, inside || keep);
      }
      self.redraw();
      return;
    }
    if (!additive) self.marked.clear();
    Row *last = nullptr;
    for (auto &row : self.rows) {
      if (plainroot::toolkit::browser_band_hits(*bounds, row.control)) {
        self.marked.insert(row.entry.name);
        last = &row;
      }
    }
    if (last) {
      self.range_anchor = last->entry.name;
      plainroot_ui_widget_accessibility_perform_action_v1(last->control, PLAINROOT_UI_ACCESSIBILITY_ACTION_FOCUS);
      self.select(*last, true);
    } else if (self.marked.empty()) {
      self.selected = nullptr;
      self.range_anchor.clear();
      for (auto &row : self.rows) plainroot_ui_selection_tile_set_selected_v1(row.control, 0);
      plainroot_toolkit_file_preview_select_v1(self.preview, nullptr);
      self.controls();
    } else {
      for (auto &row : self.rows)
        plainroot_ui_selection_tile_set_selected_v1(row.control, self.marked.contains(row.entry.name));
      self.redraw();
    }
  }

  void select_with_modifiers(Row &row, uint32_t mods, bool toggle) {
    auto &self = *this;
    const bool control = mods & PLAINROOT_UI_MODIFIER_CONTROL;
    if ((mods & PLAINROOT_UI_MODIFIER_SHIFT) && !control) {
      const auto anchor = std::find_if(rows.begin(), rows.end(),
          [&](const Row &candidate) { return candidate.entry.name == range_anchor; });
      auto target = rows.begin() + (&row - rows.data());
      if (anchor == rows.end()) range_anchor = row.entry.name;
      auto start = anchor == rows.end() ? target : anchor;
      marked.clear();
      for (auto it = std::min(start, target); it <= std::max(start, target); ++it)
        marked.insert(it->entry.name);
      select(row, true);
      return;
    }
    range_anchor = row.entry.name;
    if ((toggle || control) && marked.erase(row.entry.name)) {
      plainroot_ui_selection_tile_set_selected_v1(row.control, false);
      self.selected = nullptr;
      for (auto &candidate : self.rows) if (self.marked.contains(candidate.entry.name)) {
        self.select(candidate, true);
        break;
      }
      if (!self.selected) plainroot_toolkit_file_preview_select_v1(self.preview, nullptr);
      self.controls();
      return;
    }
    self.select(row, toggle || control);
  }

  static void activate(void *data, Widget *) {
    auto &row = *static_cast<Row *>(data);
    row.browser->select_with_modifiers(row, 0, row.browser->multiple);
  }

  static plainroot_ui_result_v1 entry_key(void *data, Widget *, const plainroot_ui_event_v1 *event,
                                         uint8_t *handled) {
    auto &row = *static_cast<Row *>(data);
    auto &self = *row.browser;
    if (event->type != PLAINROOT_UI_EVENT_KEY_DOWN ||
        event->modifiers & (PLAINROOT_UI_MODIFIER_ALT | PLAINROOT_UI_MODIFIER_SUPER))
      return PLAINROOT_UI_RESULT_OK;
    if (event->key == PLAINROOT_UI_KEY_ENTER && !event->modifiers) {
      self.focus_listing_after_load = row.entry.directory;
      self.select(row);
      self.open_selected();
    } else if (event->key == PLAINROOT_UI_KEY_BACKSPACE && !event->modifiers) {
      self.go_back();
    } else if (event->key == PLAINROOT_UI_KEY_SPACE) {
      self.select_with_modifiers(row, event->modifiers, true);
    } else if (plainroot::toolkit::browser_navigation_key(event->key)) {
      const auto target = plainroot::toolkit::browser_neighbor(self.rows.size(), &row - self.rows.data(),
          event->key, [&](size_t i) { return self.rows[i].control; });
      auto &next = self.rows[target];
      plainroot_ui_widget_accessibility_perform_action_v1(next.control, PLAINROOT_UI_ACCESSIBILITY_ACTION_FOCUS);
      if (!(event->modifiers & PLAINROOT_UI_MODIFIER_CONTROL)) {
        if (self.range_anchor.empty()) self.range_anchor = row.entry.name;
        self.select_with_modifiers(next, event->modifiers, false);
      }
    } else return PLAINROOT_UI_RESULT_OK;
    *handled = PLAINROOT_UI_EVENT_HANDLED_NO_DEFAULT;
    return PLAINROOT_UI_RESULT_OK;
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
    if (!selected || in_trash()) return;
    g_autoptr(GFile) target = g_file_get_child(folder, selected->entry.name.c_str());
    if (selected->entry.directory) {
      focus_listing_after_load = true;
      visit(target);
      return;
    }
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
  // Ignore a relative XDG config base before GLib caches the directory.
  if (const char *config = g_getenv("XDG_CONFIG_HOME");
      config && *config && !g_path_is_absolute(config))
    g_unsetenv("XDG_CONFIG_HOME");

  const char *token = g_getenv("XDG_ACTIVATION_TOKEN");
  const std::string activation_token = token ? token : "";
  g_unsetenv("XDG_ACTIVATION_TOKEN");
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
  const bool reveal = argc >= 4 && std::string_view(argv[1]) == "--reveal";
  const bool properties = argc == 3 && std::string_view(argv[1]) == "--properties";
  if ((!reveal && !properties && argc > 2) || (argc == 2 && std::string_view(argv[1]) == "--help")) {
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
  if (app && context)
    (void)plainroot_toolkit_application_follow_active_theme_v1(app, context, nullptr, 0);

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
    g_autoptr(GFile) start = g_file_new_for_path(reveal || properties ? argv[2] : argc == 2 ? argv[1] : g_get_home_dir());
    if (properties) {
      GFile *parent = g_file_get_parent(start);
      if (parent) { g_object_unref(start); start = parent; }
    }
    browser->activation_token = activation_token;
    plainroot_toolkit_file_actions_set_window_v1(browser->actions, browser->window, text.text_direction);
    plainroot_toolkit_file_preview_set_window_v1(browser->preview, browser->window);
    plainroot_toolkit_window_set_ready_callback_v1(browser->window,
      [](void *data, plainroot_toolkit_window *ready_window) {
        auto &self = *static_cast<Browser *>(data);
        if (!self.activation_token.empty()) {
          plainroot_toolkit_window_activate_v1(ready_window, self.activation_token.c_str());
          self.activation_token.clear();
        }
        plainroot_toolkit_file_preview_set_window_v1(self.preview, ready_window);
        self.load_header_icon();
      }, browser.get());
    plainroot_toolkit_window_set_resize_callback_v1(browser->window,
      [](void *data, plainroot_toolkit_window *, const plainroot_toolkit_window_state_v1 *, const plainroot_ui_rect_v1 *bounds) {
        auto &self = *static_cast<Browser *>(data);
        self.resize(bounds->width, bounds->height);
      }, browser.get());
    const bool hidden_reveal = reveal && std::any_of(argv + 3, argv + argc,
        [](const char *name) { return name[0] == '.'; });
    if (hidden_reveal) {
      browser->show_hidden = true;
      plainroot_ui_icon_button_set_checked_v1(browser->hidden_button, 1);
    }
    browser->tiles = plainroot_toolkit_tile_images_create_v1(browser->window, browser->scroll);
    browser->visit(start);
    if (reveal) for (int i = 3; i < argc; ++i) browser->reveal_names.insert(argv[i]);
    if (browser->reveal_names.size() > 1) {
      browser->multiple = true;
      plainroot_ui_icon_button_set_checked_v1(browser->multi_button, 1);
    }
    if (properties) browser->properties_path = argv[2];
    browser->connect_storage();
    browser->shortcuts();
    code = plainroot_toolkit_application_run_v1(app, error.data(), error.size()) == PLAINROOT_TOOLKIT_RESULT_OK ? 0 : 1;
    plainroot_toolkit_file_actions_destroy_v1(browser->actions);
    browser->actions = nullptr;
    plainroot_toolkit_file_preview_destroy_v1(browser->preview);
    browser->preview = nullptr;
    plainroot_toolkit_tile_images_destroy_v1(browser->tiles);
    plainroot_toolkit_window_destroy(browser->window);
  }
  if (code) std::fprintf(stderr, "%s\n", error[0] ? error.data() : tr("Could not start the file manager."));
  browser.reset();
  plainroot_toolkit_application_destroy(app);
  plainroot_ui_context_destroy(context);
  return code;
}
