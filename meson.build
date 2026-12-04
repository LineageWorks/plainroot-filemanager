project('plainroot-filemanager', 'cpp', version: '0.1.0',
  license: 'GPL-3.0-or-later', license_files: ['LICENSE'],
  meson_version: '>= 1.3.0', default_options: ['cpp_std=c++23', 'warning_level=3'])

gio = dependency('gio-2.0', version: '>= 2.66')
ui = dependency('plainroot-ui', version: '>= 0.41.0')
toolkit = dependency('plainroot-toolkit', version: '>= 0.21.0')
localization = dependency('plainroot-i18n')
preview = dependency('plainroot-toolkit-file-preview', version: '>= 0.3.0')
manager = executable('plainroot-filemanager', 'src/main.cpp', 'src/files.cpp',
  dependencies: [gio, ui, toolkit, localization, preview], install: true)
subdir('po')
install_data('data/org.plainroot.FileManager.desktop',
  install_dir: get_option('datadir') / 'applications')

listing_test = executable('listing-test', 'tests/listing.cpp', 'src/files.cpp',
  dependencies: gio, include_directories: include_directories('src'),
  build_by_default: get_option('build_tests'))
test('Local directory listing and folder names', listing_test)
browser_test = executable('browser-test', 'tests/browser.cpp', 'src/files.cpp',
  dependencies: [gio, ui, toolkit, localization, preview], include_directories: include_directories('src'),
  build_by_default: get_option('build_tests'))
test('Selection, view switching and folder opening', browser_test)
test('Command-line help', manager, args: ['--help'])

trash_test = executable('trash-test', 'tests/trash.cpp', 'src/files.cpp', dependencies: gio,
  include_directories: include_directories('src'), build_by_default: get_option('build_tests'))
test('Home and per-volume Trash restore and conflict handling', trash_test)
