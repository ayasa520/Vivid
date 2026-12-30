add_languages('c', required: true, native: false)

vivid_display_consumer_inc = include_directories('.')

vivid_display_consumer_deps = [
  dependency('glib-2.0'),
  dependency('gobject-2.0'),
  dependency('gio-2.0'),
  dependency('gio-unix-2.0'),
  dependency('json-glib-1.0'),
  dependency('gtk4', version: '>=4.14'),
  dependency('libdrm'),
  dependency('vulkan'),
  meson.get_compiler('c').find_library('m'),
]

vivid_display_consumer_sources = files(
  '../../../common/vivid_audio_spectrum.c',
  '../../../common/vivid_drm_sync.c',
  '../../../common/vivid_vulkan_backend.c',
  '../../../common/vivid_vulkan_blit.c',
  'vivid_display_consumer_audio_spectrum.c',
  'vivid_display_consumer_buffer_paintable.c',
  'vivid_display_consumer_dmabuf_texture.c',
  'vivid_display_consumer_receiver.c',
)

vivid_display_consumer_headers = files(
  'vivid_display_consumer_audio_spectrum.h',
  'vivid_display_consumer_buffer_paintable.h',
  'vivid_display_consumer_dmabuf_texture.h',
  'vivid_display_consumer_receiver.h',
)

# Wayland import is an optional enhancement. Older build hosts and GDK
# backends without native Wayland access retain the Vulkan relay.
wayland_sources = []
wayland_args = []
wayland = dependency('wayland-client', required: false)
gtk_wayland = dependency('gtk4-wayland', required: false)
protocols = dependency('wayland-protocols', version: '>=1.34', required: false)
scanner = find_program('wayland-scanner', required: false)
if wayland.found() and gtk_wayland.found() and protocols.found() and scanner.found()
  vivid_display_consumer_deps += [wayland, gtk_wayland]
  wayland_sources += files('../../../common/vivid_wayland_direct.c')
  viewport_test = executable(
    'vivid_wayland_viewport_test',
    files('../../../common/tests/vivid_wayland_viewport_test.c'),
    include_directories: [include_directories('../../../common'), vivid_display_protocol_inc],
    dependencies: [wayland, dependency('glib-2.0')],
  )
  test('vivid_wayland_viewport', viewport_test)
  wayland_args += ['-DVIVID_HAVE_WAYLAND_DIRECT']
  protocol_dir = protocols.get_variable(pkgconfig: 'pkgdatadir')
  xmls = {
    'viewporter': 'stable/viewporter',
    'linux-dmabuf-v1': 'stable/linux-dmabuf',
    'linux-drm-syncobj-v1': 'staging/linux-drm-syncobj',
  }
  if import('fs').exists(protocol_dir / 'staging/color-representation/color-representation-v1.xml')
    xmls += {'color-representation-v1': 'staging/color-representation'}
    wayland_args += ['-DVIVID_HAVE_COLOR_REPRESENTATION']
  endif
  foreach name, subdir_name : xmls
    foreach mode, ext : {'client-header': 'h', 'private-code': 'c'}
      wayland_sources += [custom_target(name + '-' + mode,
        input: protocol_dir / subdir_name / (name + '.xml'),
        output: name + '-protocol.' + ext,
        command: [scanner, mode, '@INPUT@', '@OUTPUT@'])]
    endforeach
  endforeach
endif

vivid_display_consumer_lib = library(
  'VividDisplayConsumer',
  vivid_display_consumer_sources,
  wayland_sources,
  include_directories: [
    vivid_display_consumer_inc,
    vivid_display_protocol_inc,
    include_directories('../../../common'),
  ],
  dependencies: vivid_display_consumer_deps,
  c_args: ['-DWW_HAVE_VULKAN'] + wayland_args,
  link_with: vivid_display_protocol_lib,
  version: '0.1.0',
  soversion: '0',
  install_rpath: '$ORIGIN',
  install: true,
  install_dir: display_consumer_lib_install_dir,
)

gnome.generate_gir(
  vivid_display_consumer_lib,
  sources: vivid_display_consumer_headers + vivid_display_consumer_sources,
  namespace: 'VividDisplayConsumer',
  nsversion: '1.0',
  identifier_prefix: 'VividDisplayConsumer',
  symbol_prefix: 'vivid_display_consumer',
  includes: [
    'GObject-2.0',
    'Gio-2.0',
    'Gdk-4.0',
  ],
  dependencies: vivid_display_consumer_deps,
  extra_args: [
    '--warn-all',
  ],
  install: true,
  install_dir_gir: display_consumer_gir_install_dir,
  install_dir_typelib: display_consumer_typelib_install_dir,
)

vivid_frame_sync_test = executable(
  'vivid_frame_sync_test',
  files('../../../common/tests/vivid_frame_sync_test.c'),
  include_directories: [
    include_directories('../../../common'),
    vivid_display_protocol_inc,
  ],
  dependencies: vivid_display_consumer_deps,
  link_with: [vivid_display_consumer_lib, vivid_display_protocol_lib],
)
test('vivid_frame_sync', vivid_frame_sync_test)

vivid_display_consumer_receiver_test = executable(
  'vivid_display_consumer_receiver_test',
  files(
    'tests/vivid_display_consumer_receiver_test.c',
  ),
  include_directories: [
    vivid_display_consumer_inc,
    vivid_display_protocol_inc,
  ],
  dependencies: vivid_display_consumer_deps,
  link_with: [
    vivid_display_consumer_lib,
    vivid_display_protocol_lib,
  ],
)

test(
  'vivid_display_consumer_receiver',
  vivid_display_consumer_receiver_test,
)

vivid_vulkan_blit_test = executable(
  'vivid_vulkan_blit_test',
  files('../../../common/tests/vivid_vulkan_blit_test.c'),
  include_directories: include_directories('../../../common'),
  dependencies: [dependency('glib-2.0'), dependency('vulkan')],
  c_args: ['-DWW_HAVE_VULKAN'],
  link_with: vivid_display_consumer_lib,
)
test('vivid_vulkan_blit', vivid_vulkan_blit_test)
