test_protocol = executable(
  'test_protocol',
  files('test_protocol.c'),
  link_with: syna_core_lib,
  dependencies: [
    tod_dep,
    glib_dep,
    gio_dep,
    gusb_dep,
    crypto_dep,
    dependency('libfprint-2'),
  ],
  include_directories: include_directories('../src'),
  c_args: [
    '-DTOD_MODULE_PATH="@0@"'.format(tod_module.full_path()),
  ],
)

test('protocol-unit-tests', test_protocol, depends: tod_module)
