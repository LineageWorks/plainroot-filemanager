# Plainroot File Manager

Browse local folders, open files with their default desktop application, and
create folders and files from templates. The file manager starts in your home
folder or in the directory passed on the command line. It lists folders first and sorts filenames in
locale order. Hidden entries can be shown with the visibility control.

From the `plainroot-desktop-consumers` workspace, run:

```sh
just build-filemanager
just --set locale de run-filemanager ~/Documents
```

For standalone builds, install Meson, Ninja, gettext, GIO, plainroot-core, plainroot-i18n,
plainroot-image, plainroot-ui, plainroot-storage-client, plainroot-toolkit
and its file-preview library, then run:

```sh
meson setup build -Dbuild_tests=true
meson compile -C build
meson test -C build
```

Click a file to select it, double-click to open it, or right-click to select
it and open its actions. The Menu key and Shift+F10 open actions for the
focused file.

Choose **More → New from template** in a local folder. Select a template,
enter the new file name, and choose **Create**. The list reads visible,
readable regular files directly inside your configured XDG Templates
directory. File Manager preserves existing destination files and copies the
template bytes without running them.

Arrow keys move through the list or grid. Enter opens the focused entry and
Backspace returns to the previous folder. In a multiple-selection view,
Shift-click or Shift+Arrow extends a range. Ctrl-click and Ctrl+Shift-click
toggle individual entries, as does Space on the focused entry.
Drag a selection rectangle over entries to highlight them as you move.
Release to keep the selection or press Escape to cancel. Hold Ctrl while
dragging to add entries to the existing selection.
The preview shows a randomly sampled frame for supported local videos.

The browser uses a Places sidebar on wide windows, an icon rail at medium
width, and a Places menu in compact windows. The breadcrumbs scroll
horizontally and keep the current folder in view when navigating. Ctrl+F
filters the current folder by name. Clear the filter from the toolbar or
navigate to a different folder to see its full contents.

Use **Preview** to toggle the side pane in wide windows or open a sheet
in compact windows. **More** offers a floating-mode toggle on supported
Hyprland sessions. Install the Plainroot Art icon themes for the application
icon and header mark.

Use **Back** and **Forward** (Alt+Left and Alt+Right) to revisit folders.
Ctrl+L edits the location. F2 renames the selected entry. **Select multiple**
toggles individual files and folders. Choose **More → Cut**, navigate to
the destination, and choose **More → Move here**. Moves stay within the
current manager window. A name conflict stops the move, leaves both entries
intact and keeps the remaining items available to retry.

**Places** includes mounted drives reported by the Plainroot storage service
and **Trash**. It also shows local folders from the GTK bookmarks shared with
File Chooser. Choose **More → Refresh** to pick up bookmark changes.
Select a trashed item to see its original path and deletion
date, then choose **More → Restore**. An existing destination is preserved.
**Open With…** launches a file once. **Set default application…** also saves
the selected handler for its MIME type.

The package installs local URI handlers for `org.freedesktop.FileManager1`
and `org.freedesktop.Application` on the session bus. A reveal request groups
items in the same directory in one window and selects them, including hidden
entries. The launcher forwards Wayland activation tokens to the mapped window.
A thumbnail for a visible image in grid mode uses the freedesktop normal-size
cache under `$XDG_CACHE_HOME/thumbnails/normal`.
