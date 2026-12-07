project('libfprint-2-tod1-synaptics-hp', 'c',
  version: '1.0.0',
  license: 'LGPL-2.1-or-later',
  default_options: [
    'c_std=gnu11',
    'warning_level=2',
    'werror=true',
    'buildtype=release',
  ]
)

cc = meson.get_compiler('c')

tod_dep     = dependency('libfprint-2-tod-1', version: '>= 1.90.0')
glib_dep    = dependency('glib-2.0', version: '>= 2.68')
gio_dep     = dependency('gio-2.0', version: '>= 2.68')
gio_unix_dep = dependency('gio-unix-2.0', version: '>= 2.68')
gusb_dep    = dependency('gusb', version: '>= 0.3.0')
crypto_dep  = dependency('libcrypto')

tod_dir = get_option('tod_driver_dir')
if tod_dir == ''
  tod_dir = tod_dep.get_variable(pkgconfig: 'tod_driversdir',
    default_value: join_paths(get_option('prefix'), get_option('libdir'), 'libfprint-2', 'tod-1'))
endif

udev_dir = get_option('udev_rules_dir')
if udev_dir == ''
  udev_dep = dependency('udev', required: false)
  if udev_dep.found()
    udev_dir = join_paths(udev_dep.get_variable(pkgconfig: 'udevdir'), 'rules.d')
  else
    udev_dir = '/lib/udev/rules.d'
  endif
endif

systemd_unit_dir = get_option('systemd_unit_dir')
if systemd_unit_dir == ''
  systemd_dep = dependency('systemd', required: false)
  if systemd_dep.found()
    systemd_unit_dir = systemd_dep.get_variable(pkgconfig: 'systemdsystemunitdir')
  else
    systemd_unit_dir = '/usr/lib/systemd/system'
  endif
endif

subdir('src')
subdir('tests')

install_data(
  'udev/60-synaptics-hp-tod.rules',
  install_dir: udev_dir,
)

install_data(
  'systemd/10-synaptics-hp-tod.conf',
  install_dir: join_paths(systemd_unit_dir, 'fprintd.service.d'),
)
