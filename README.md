# Plainroot File Manager

Browse local folders, open files with their default desktop application, and
create folders. The file manager starts in your home folder or in the directory
passed on the command line. It lists folders first and sorts filenames in
locale order. Hidden entries are omitted.

From the `plainroot-desktop-consumers` workspace, run:

```sh
just build-filemanager
just --set locale de run-filemanager ~/Documents
```

For standalone builds, install Meson, Ninja, gettext, GIO, plainroot-i18n,
plainroot-ui and plainroot-toolkit, then run:

```sh
meson setup build
meson compile -C build
meson test -C build
```
