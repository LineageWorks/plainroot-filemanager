project('plainroot-filemanager', 'cpp', version: '0.1.0',
  license: 'GPL-3.0-or-later', license_files: ['LICENSE'],
  meson_version: '>= 1.3.0', default_options: ['cpp_std=c++23', 'warning_level=3'])

gio = dependency('gio-2.0', version: '>= 2.66')
core = dependency('plainroot-core', version: '>= 0.12.0')
storage = dependency('plainroot-storage-client')
ui = dependency('plainroot-ui', version: '>= 0.47.0')
toolkit = dependency('plainroot-toolkit', version: '>= 0.30.0')
localization = dependency('plainroot-i18n')
image = dependency('plainroot-image')
preview = dependency('plainroot-toolkit-file-preview', version: '>= 0.6.0')
manager = executable('plainroot-filemanager', 'src/main.cpp', 'src/files.cpp',
  dependencies: [gio, core, storage, ui, toolkit, localization, image, preview], install: true)
subdir('po')
install_data('data/org.plainroot.FileManager.desktop',
  install_dir: get_option('datadir') / 'applications')

listing_test = executable('listing-test', 'tests/listing.cpp', 'src/files.cpp',
  dependencies: [gio, core], include_directories: include_directories('src'),
  build_by_default: get_option('build_tests'))
test('Local directory listing and folder names', listing_test)
templates_test = executable('templates-test', 'tests/templates.cpp', 'src/files.cpp',
  dependencies: [gio, core], include_directories: include_directories('src'),
  build_by_default: get_option('build_tests'))
foreach templates_dir : ['localized', 'absolute', 'disabled', 'missing']
  test('XDG ordinary file templates - ' + templates_dir, templates_test, args: [templates_dir])
endforeach
browser_test = executable('browser-test', 'tests/browser.cpp', 'src/files.cpp',
  dependencies: [gio, core, storage, ui, toolkit, localization, image, preview], include_directories: include_directories('src'),
  build_by_default: get_option('build_tests'))
test('Selection, view switching and folder opening', browser_test)
foreach config_base : ['relative', 'absolute', 'empty', 'unset']
  test('File Manager Places config base - ' + config_base, browser_test, args: [config_base])
endforeach
test('Command-line help', manager, args: ['--help'])

broker = executable('plainroot-filemanager-service', 'src/service.cpp', dependencies: gio, install: true)
foreach name : ['org.plainroot.FileManager', 'org.freedesktop.FileManager1']
  configure_file(input: 'data/filemanager.service.in', output: name + '.service',
    configuration: {'NAME': name, 'BROKER': get_option('prefix') / get_option('bindir') / 'plainroot-filemanager-service'},
    install_dir: get_option('datadir') / 'dbus-1/services')
endforeach
test('FileManager1 and desktop cold and warm activation', find_program('python3'),
  args: [files('tests/service.py'), broker])
trash_test = executable('trash-test', 'tests/trash.cpp', 'src/files.cpp', dependencies: [gio, core],
  include_directories: include_directories('src'), build_by_default: get_option('build_tests'))
test('Home and per-volume Trash restore and conflict handling', trash_test)
