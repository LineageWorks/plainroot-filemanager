# Changelog

## Unreleased

- Create files from the configured XDG Templates directory without overwriting existing entries.
- Fall back to `$HOME/.config` for Places and GTK bookmarks when
  `XDG_CONFIG_HOME` is relative.
- Open local GTK bookmarks from Places with their saved labels. Refresh reloads
  the bookmark file alongside the current folder.
