project('fingerprint-driver-hardware', 'c',
  version: '2.9.7',
  license: 'GPL-3.0-or-later',
  default_options: ['c_std=gnu11', 'warning_level=2', 'werror=true', 'buildtype=release'],
)

gtk_dep = dependency('gtk4', version: '>= 4.12')
adw_dep = dependency('libadwaita-1', version: '>= 1.5')
gio_dep = dependency('gio-2.0', version: '>= 2.68')
gusb_dep = dependency('gusb', version: '>= 0.3.0')

fingerprint_app = executable(
  'fingerprint-driver-hardware',
  'main.c',
  dependencies: [gtk_dep, adw_dep, gio_dep, gusb_dep],
  install: true,
)

install_data(
  'com.uzairshahid.FingerprintDriverHardware.desktop',
  install_dir: join_paths(get_option('datadir'), 'applications'),
)

install_data(
  'com.uzairshahid.FingerprintDriverHardware.policy',
  install_dir: join_paths(get_option('datadir'), 'polkit-1', 'actions'),
)

install_subdir(
  'icons/hicolor',
  install_dir: join_paths(get_option('datadir'), 'icons'),
)

status_test = executable(
  'test-status-messages',
  'test_status.c',
  dependencies: [gtk_dep, adw_dep, gio_dep, gusb_dep],
)
test('status-messages', status_test)
