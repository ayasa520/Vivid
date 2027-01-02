cmake_minimum_required(VERSION 3.16)
project(vivid-producer-daemon LANGUAGES C CXX)

include(GNUInstallDirs)
include(CTest)

find_package(PkgConfig REQUIRED)
find_package(PNG REQUIRED)
pkg_check_modules(GBM REQUIRED gbm)
pkg_check_modules(LIBDRM REQUIRED IMPORTED_TARGET libdrm)
pkg_check_modules(VULKAN REQUIRED vulkan)
pkg_check_modules(GLIB REQUIRED IMPORTED_TARGET glib-2.0)
pkg_check_modules(GIO REQUIRED IMPORTED_TARGET gio-2.0)
pkg_check_modules(GIO_UNIX REQUIRED gio-unix-2.0)
pkg_check_modules(JSON_GLIB REQUIRED IMPORTED_TARGET json-glib-1.0)

set(VIVID_PRODUCER_DAEMON_SOURCES
  vivid_producer.c
  vivid_auto_policy.c
  vivid_frame_clock.c
  vivid_frame_delivery.c
  vivid_wallpaper_transition.c
  vivid_playlist.c
  vivid_json.c
  vivid_window_facts.c
  vivid_route_table.c
  vivid_producer_config.c
  vivid_render_layout.c
  vivid_dmabuf_caps.c
  vivid_dmabuf_negotiation.c
  vivid_unbind_ack_tracker.c
  vivid_renderer_registry.c
  vivid_renderer_process.c
  vivid_renderer_manager.c
  vivid_producer_renderer_process.c
  ../renderer_host/vivid_renderer_transport.c
  ../graphics/vivid_gpu_devices.c
  ../protocol/vivid_display_codec.c
)

set(VIVID_PRODUCER_DAEMON_INCLUDE_DIRS
  ${CMAKE_CURRENT_SOURCE_DIR}
  ${CMAKE_CURRENT_SOURCE_DIR}/../graphics
  ${CMAKE_CURRENT_SOURCE_DIR}/../protocol
  ${CMAKE_CURRENT_SOURCE_DIR}/../renderer_api
  ${CMAKE_CURRENT_SOURCE_DIR}/../renderer_host
)

set(VIVID_PRODUCER_DAEMON_PKG_INCLUDE_DIRS
  ${GBM_INCLUDE_DIRS}
  ${LIBDRM_INCLUDE_DIRS}
  ${VULKAN_INCLUDE_DIRS}
  ${GLIB_INCLUDE_DIRS}
  ${GIO_INCLUDE_DIRS}
  ${GIO_UNIX_INCLUDE_DIRS}
  ${JSON_GLIB_INCLUDE_DIRS}
)

set(VIVID_PRODUCER_DAEMON_CFLAGS
  ${GBM_CFLAGS_OTHER}
  ${LIBDRM_CFLAGS_OTHER}
  ${VULKAN_CFLAGS_OTHER}
  ${GLIB_CFLAGS_OTHER}
  ${GIO_CFLAGS_OTHER}
  ${GIO_UNIX_CFLAGS_OTHER}
  ${JSON_GLIB_CFLAGS_OTHER}
)

set(VIVID_PRODUCER_DAEMON_LIBS
  ${GBM_LIBRARIES}
  ${LIBDRM_LIBRARIES}
  ${VULKAN_LIBRARIES}
  ${GLIB_LIBRARIES}
  ${GIO_LIBRARIES}
  ${GIO_UNIX_LIBRARIES}
  ${JSON_GLIB_LIBRARIES}
  m
)

# Embed the transition kernel so the daemon can run from the same binary
# in a development tree, an AppImage or the Flatpak sandbox.
find_program(VIVID_GLSLANG NAMES glslangValidator glslang)
if(VIVID_GLSLANG)
  set(VIVID_SHADER_COMMAND "${VIVID_GLSLANG}" -V -x)
else()
  find_program(VIVID_GLSLC NAMES glslc REQUIRED)
  set(VIVID_SHADER_COMMAND "${VIVID_GLSLC}" -mfmt=num)
endif()
set(VIVID_TRANSITION_SHADER "${CMAKE_CURRENT_BINARY_DIR}/vivid_transition_shader.inc")
add_custom_command(
  OUTPUT "${VIVID_TRANSITION_SHADER}"
  COMMAND ${VIVID_SHADER_COMMAND} -o "${VIVID_TRANSITION_SHADER}"
          "${CMAKE_CURRENT_SOURCE_DIR}/../graphics/vivid_transition.comp"
  DEPENDS ../graphics/vivid_transition.comp ../graphics/vivid_transition_effect.h
  VERBATIM
)
add_library(vivid_transition_gpu STATIC
  "${VIVID_TRANSITION_SHADER}"
  ../graphics/vivid_screenshot.cpp
  ../graphics/vivid_transition_gpu.cpp
  ../graphics/vivid_vulkan_dmabuf_import.c
  ../graphics/vivid_vulkan_route.cpp
  ../graphics/vivid_vulkan_transfer.cpp
)
target_compile_features(vivid_transition_gpu PRIVATE cxx_std_20)
target_compile_definitions(vivid_transition_gpu PRIVATE VIVID_REPEATED_VULKAN_INSTANCES)
target_include_directories(vivid_transition_gpu PRIVATE
  ${CMAKE_CURRENT_BINARY_DIR} ${VIVID_PRODUCER_DAEMON_INCLUDE_DIRS} ${VULKAN_INCLUDE_DIRS})
target_link_libraries(vivid_transition_gpu PRIVATE
  PkgConfig::LIBDRM PkgConfig::GIO PNG::PNG ${VULKAN_LIBRARIES} ${CMAKE_DL_LIBS})

add_executable(vivid-producer ${VIVID_PRODUCER_DAEMON_SOURCES})
target_include_directories(vivid-producer PRIVATE
  ${VIVID_PRODUCER_DAEMON_INCLUDE_DIRS}
  ${VIVID_PRODUCER_DAEMON_PKG_INCLUDE_DIRS}
)
target_compile_options(vivid-producer PRIVATE ${VIVID_PRODUCER_DAEMON_CFLAGS})
target_compile_definitions(vivid-producer PRIVATE
  VIVID_WEBUI_DIR="${CMAKE_INSTALL_FULL_DATADIR}/vivid-producer/webui")
target_link_libraries(vivid-producer PRIVATE vivid_transition_gpu ${VIVID_PRODUCER_DAEMON_LIBS})

set(VIVID_REPO_ROOT ${CMAKE_CURRENT_SOURCE_DIR}/../../..)
set(VIVID_PROTOCOL_GEN ${VIVID_REPO_ROOT}/tools/protocol_gen.sh)
set(VIVID_DISPLAY_PROTOCOL_SPEC ${CMAKE_CURRENT_SOURCE_DIR}/../protocol/vivid_display_v1.toml)
set(VIVID_RENDERER_PROTOCOL_SPEC ${CMAKE_CURRENT_SOURCE_DIR}/../protocol/vivid_renderer_v1.toml)
set(VIVID_PROTOCOL_GEN_PY ${CMAKE_CURRENT_SOURCE_DIR}/../protocol/protocol_gen.py)
set(VIVID_RENDERER_PROTOCOL_GEN_PY ${CMAKE_CURRENT_SOURCE_DIR}/../protocol/renderer_protocol_codegen.py)
set(VIVID_PROTOCOL_CHECK_STAMP ${CMAKE_CURRENT_BINARY_DIR}/vivid_protocol_check.stamp)
set(VIVID_PROTOCOL_GENERATED
  ${CMAKE_CURRENT_SOURCE_DIR}/../protocol/vivid_display_protocol_ids.h
  ${VIVID_REPO_ROOT}/consumer/gnome/src/protocol/vivid_display_protocol_ids.h
  ${VIVID_REPO_ROOT}/consumer/gnome/extension/shell/helper/protocol-constants.js
  ${VIVID_REPO_ROOT}/consumer/kde/src/qml_module/vivid_protocol_constants.hpp
  ${VIVID_REPO_ROOT}/consumer/kde/src/qml_module/vivid_protocol_cpp.hpp
  ${CMAKE_CURRENT_SOURCE_DIR}/../webui/vivid_protocol_constants.py
  ${CMAKE_CURRENT_SOURCE_DIR}/../webui/vivid_protocol_codec.py
  ${CMAKE_CURRENT_SOURCE_DIR}/../webui/vivid_protocol_meta.py
  ${CMAKE_CURRENT_SOURCE_DIR}/../protocol/vivid_display_protocol_json.h
  ${VIVID_REPO_ROOT}/consumer/gnome/src/protocol/vivid_display_protocol_json.h
  ${VIVID_REPO_ROOT}/consumer/gnome/extension/shell/helper/protocol-json-fields.js
  ${VIVID_REPO_ROOT}/consumer/kde/src/qml_module/vivid_protocol_json_fields.hpp
  ${CMAKE_CURRENT_SOURCE_DIR}/../webui/vivid_protocol_json_fields.py
  ${CMAKE_CURRENT_SOURCE_DIR}/../webui/vivid_protocol_config_keys.py
  ${CMAKE_CURRENT_SOURCE_DIR}/vivid_producer_config_schema.h
  ${VIVID_REPO_ROOT}/consumer/gnome/extension/shell/helper/protocol-codec.js
  ${VIVID_REPO_ROOT}/consumer/gnome/extension/shell/helper/protocol-meta.js
  ${VIVID_REPO_ROOT}/consumer/kde/src/qml_module/vivid_protocol_meta.hpp
  ${CMAKE_CURRENT_SOURCE_DIR}/../protocol/vivid_display_protocol.h
  ${VIVID_REPO_ROOT}/consumer/gnome/src/protocol/vivid_display_protocol.h
  ${CMAKE_CURRENT_SOURCE_DIR}/../protocol/vivid_display_codec.c
  ${CMAKE_CURRENT_SOURCE_DIR}/../protocol/vivid_renderer_protocol.h
  ${VIVID_REPO_ROOT}/consumer/gnome/src/protocol/vivid_display_codec.c
  ${VIVID_REPO_ROOT}/docs/protocols-reference.md
  ${VIVID_REPO_ROOT}/docs/renderer-protocol-reference.md
)

add_custom_command(
  OUTPUT ${VIVID_PROTOCOL_CHECK_STAMP}
  COMMAND ${VIVID_PROTOCOL_GEN} --check
  COMMAND ${CMAKE_COMMAND} -E touch ${VIVID_PROTOCOL_CHECK_STAMP}
  DEPENDS
    ${VIVID_DISPLAY_PROTOCOL_SPEC}
    ${VIVID_RENDERER_PROTOCOL_SPEC}
    ${VIVID_PROTOCOL_GEN_PY}
    ${VIVID_RENDERER_PROTOCOL_GEN_PY}
    ${VIVID_PROTOCOL_GEN}
    ${VIVID_PROTOCOL_GENERATED}
  COMMENT "Checking generated protocol bindings are in sync"
  VERBATIM
)

add_custom_target(vivid_protocol_check DEPENDS ${VIVID_PROTOCOL_CHECK_STAMP})
add_dependencies(vivid-producer vivid_protocol_check)

# The WebUI starts the chooser only on user request. It must run in the
# producer's sandbox so that the portal grants access to the right app.
add_executable(vivid-choose-directory ../webui/vivid_choose_directory.c)
target_link_libraries(vivid-choose-directory PRIVATE PkgConfig::GIO)

install(
  TARGETS vivid-producer vivid-choose-directory
  RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR}
  COMPONENT producer_daemon
)

if(BUILD_TESTING)
  add_executable(vivid_dmabuf_caps_test
    tests/vivid_dmabuf_caps_test.c
    vivid_dmabuf_caps.c
    vivid_dmabuf_negotiation.c
    vivid_json.c
  )
  target_link_libraries(vivid_dmabuf_caps_test PRIVATE PkgConfig::LIBDRM PkgConfig::JSON_GLIB m)
  add_test(NAME vivid_dmabuf_caps COMMAND vivid_dmabuf_caps_test)

  add_executable(vivid_json_test tests/vivid_json_test.c vivid_json.c)
  target_link_libraries(vivid_json_test PRIVATE PkgConfig::JSON_GLIB m)
  add_test(NAME vivid_json COMMAND vivid_json_test)

  add_executable(vivid_producer_config_test
    tests/vivid_producer_config_test.c vivid_producer_config.c vivid_json.c)
  target_link_libraries(vivid_producer_config_test PRIVATE PkgConfig::JSON_GLIB m)
  add_test(NAME vivid_producer_config COMMAND vivid_producer_config_test)

  add_executable(vivid_playlist_test
    tests/vivid_playlist_test.c vivid_playlist.c vivid_producer_config.c vivid_json.c)
  target_compile_definitions(vivid_playlist_test PRIVATE VIVID_WEBUI_DIR="${CMAKE_CURRENT_SOURCE_DIR}/../webui")
  target_link_libraries(vivid_playlist_test PRIVATE PkgConfig::JSON_GLIB PkgConfig::GIO m)
  add_test(NAME vivid_playlist COMMAND vivid_playlist_test)
  set_tests_properties(vivid_playlist PROPERTIES TIMEOUT 15
    ENVIRONMENT "DBUS_SESSION_BUS_ADDRESS=unix:path=/nonexistent;VIVID_WEBUI_ROOT=;VIVID_PYTHON=;PYTHONDONTWRITEBYTECODE=1")

  add_executable(vivid_gpu_devices_test
    tests/vivid_gpu_devices_test.c
    ../graphics/vivid_gpu_devices.c
  )
  target_include_directories(vivid_gpu_devices_test PRIVATE
    ${VIVID_PRODUCER_DAEMON_INCLUDE_DIRS} ${VULKAN_INCLUDE_DIRS})
  target_link_libraries(vivid_gpu_devices_test PRIVATE
    PkgConfig::LIBDRM PkgConfig::GLIB ${VULKAN_LIBRARIES})
  add_test(NAME vivid_gpu_devices COMMAND vivid_gpu_devices_test)

  add_executable(vivid_screenshot_test
    ../graphics/tests/vivid_screenshot_test.c ../graphics/vivid_gpu_devices.c)
  target_include_directories(vivid_screenshot_test PRIVATE
    ${VIVID_PRODUCER_DAEMON_INCLUDE_DIRS} ${VULKAN_INCLUDE_DIRS})
  target_link_libraries(vivid_screenshot_test PRIVATE
    vivid_transition_gpu PkgConfig::LIBDRM PkgConfig::GIO PNG::PNG)
  add_test(NAME vivid_screenshot COMMAND vivid_screenshot_test)

  add_executable(vivid_transition_gpu_test
    ../graphics/tests/vivid_transition_gpu_test.c
    ../graphics/vivid_gpu_devices.c
  )
  target_include_directories(vivid_transition_gpu_test PRIVATE
    ${VIVID_PRODUCER_DAEMON_INCLUDE_DIRS} ${GBM_INCLUDE_DIRS} ${VULKAN_INCLUDE_DIRS})
  target_link_libraries(vivid_transition_gpu_test PRIVATE
    vivid_transition_gpu PkgConfig::LIBDRM PkgConfig::GLIB ${GBM_LIBRARIES} m)
  add_test(NAME vivid_transition_gpu COMMAND vivid_transition_gpu_test)
  set_tests_properties(vivid_transition_gpu PROPERTIES TIMEOUT 20 SKIP_RETURN_CODE 77)

  add_executable(vivid_frame_sync_test
    tests/vivid_frame_sync_test.c
    vivid_frame_delivery.c
    vivid_dmabuf_negotiation.c
    ../protocol/vivid_display_codec.c
    ../renderer_host/vivid_renderer_release_timeline.c
  )
  target_include_directories(vivid_frame_sync_test PRIVATE ${VIVID_PRODUCER_DAEMON_INCLUDE_DIRS})
  target_link_libraries(vivid_frame_sync_test PRIVATE PkgConfig::LIBDRM PkgConfig::GIO PkgConfig::JSON_GLIB)
  add_test(NAME vivid_frame_sync COMMAND vivid_frame_sync_test)
  set_tests_properties(vivid_frame_sync PROPERTIES TIMEOUT 10)

  add_executable(vivid_frame_clock_test tests/vivid_frame_clock_test.c vivid_frame_clock.c)
  target_link_libraries(vivid_frame_clock_test PRIVATE PkgConfig::GLIB)
  add_test(NAME vivid_frame_clock COMMAND vivid_frame_clock_test)

  add_executable(vivid_render_layout_test tests/vivid_render_layout_test.c vivid_render_layout.c)
  target_link_libraries(vivid_render_layout_test PRIVATE PkgConfig::GLIB)
  add_test(NAME vivid_render_layout COMMAND vivid_render_layout_test)

  add_executable(vivid_route_table_test
    tests/vivid_route_table_test.c vivid_route_table.c vivid_producer_config.c
    vivid_auto_policy.c vivid_window_facts.c vivid_json.c)
  target_include_directories(vivid_route_table_test PRIVATE ${VIVID_PRODUCER_DAEMON_INCLUDE_DIRS})
  target_link_libraries(vivid_route_table_test PRIVATE PkgConfig::JSON_GLIB m)
  add_test(NAME vivid_route_table COMMAND vivid_route_table_test)

  add_executable(vivid_dmabuf_negotiation_test
    tests/vivid_dmabuf_negotiation_test.c
    vivid_dmabuf_negotiation.c
  )
  target_include_directories(vivid_dmabuf_negotiation_test PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}
    ${LIBDRM_INCLUDE_DIRS}
    ${GLIB_INCLUDE_DIRS}
  )
  target_compile_options(vivid_dmabuf_negotiation_test PRIVATE
    ${LIBDRM_CFLAGS_OTHER}
    ${GLIB_CFLAGS_OTHER}
  )
  target_link_libraries(vivid_dmabuf_negotiation_test PRIVATE
    ${LIBDRM_LIBRARIES}
    ${GLIB_LIBRARIES}
  )
  add_test(NAME vivid_dmabuf_negotiation COMMAND vivid_dmabuf_negotiation_test)

  add_executable(vivid_unbind_ack_tracker_test
    tests/vivid_unbind_ack_tracker_test.c
    vivid_unbind_ack_tracker.c
  )
  target_include_directories(vivid_unbind_ack_tracker_test PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}
    ${GLIB_INCLUDE_DIRS}
  )
  target_compile_options(vivid_unbind_ack_tracker_test PRIVATE ${GLIB_CFLAGS_OTHER})
  target_link_libraries(vivid_unbind_ack_tracker_test PRIVATE ${GLIB_LIBRARIES})
  add_test(NAME vivid_unbind_ack_tracker COMMAND vivid_unbind_ack_tracker_test)

  add_executable(vivid_renderer_host_lifecycle_test
    ../renderer_host/tests/vivid_renderer_host_lifecycle_test.c
    ../renderer_host/vivid_renderer_host.c
    ../renderer_host/vivid_renderer_transport.c
  )
  target_include_directories(vivid_renderer_host_lifecycle_test PRIVATE
    ${VIVID_PRODUCER_DAEMON_INCLUDE_DIRS}
    ${GIO_INCLUDE_DIRS}
  )
  target_compile_options(vivid_renderer_host_lifecycle_test PRIVATE ${GIO_CFLAGS_OTHER})
  target_link_libraries(vivid_renderer_host_lifecycle_test PRIVATE ${GIO_LIBRARIES})
  add_test(NAME vivid_renderer_host_lifecycle COMMAND vivid_renderer_host_lifecycle_test)
  set_tests_properties(vivid_renderer_host_lifecycle PROPERTIES TIMEOUT 10)

  add_executable(vivid_renderer_frame_pump_test
    ../renderer_host/tests/vivid_renderer_frame_pump_test.c
    ../renderer_host/vivid_renderer_frame_pump.c
  )
  target_include_directories(vivid_renderer_frame_pump_test PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../renderer_host
    ${GLIB_INCLUDE_DIRS}
  )
  target_compile_options(vivid_renderer_frame_pump_test PRIVATE ${GLIB_CFLAGS_OTHER})
  target_link_libraries(vivid_renderer_frame_pump_test PRIVATE ${GLIB_LIBRARIES})
  add_test(NAME vivid_renderer_frame_pump COMMAND vivid_renderer_frame_pump_test)
  set_tests_properties(vivid_renderer_frame_pump PROPERTIES TIMEOUT 10)
endif()
