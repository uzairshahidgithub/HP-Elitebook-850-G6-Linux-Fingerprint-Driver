core_sources = files(
  'syna_tables_data.c',
  'syna_usb.c',
  'syna_tls.c',
  'syna_flash.c',
  'syna_capture.c',
  'syna_tudor.c',
)

tod_module = shared_module(
  'fprint-2-tod1-synaptics-hp',
  core_sources + files('syna_hp_driver.c'),
  dependencies: [
    tod_dep,
    glib_dep,
    gio_dep,
    gio_unix_dep,
    gusb_dep,
    crypto_dep,
  ],
  c_args: [
    '-DG_LOG_DOMAIN="libfprint-synaptics-hp"',
    '-DSYNA_STATE_DIR="/var/lib/synaptics-hp-tod"',
  ],
  name_prefix: 'lib',
  gnu_symbol_visibility: 'default',
  install: true,
  install_dir: tod_dir,
)

syna_core_lib = static_library(
  'syna_core_test',
  core_sources,
  dependencies: [
    tod_dep,
    glib_dep,
    gio_dep,
    gusb_dep,
    crypto_dep,
  ],
  c_args: [
    '-DG_LOG_DOMAIN="libfprint-synaptics-hp"',
    '-DSYNA_STATE_DIR="/tmp/synaptics-hp-tod-test"',
  ],
)
