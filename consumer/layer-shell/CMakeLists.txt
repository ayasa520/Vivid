cmake_minimum_required(VERSION 3.24)

set(VIVID_LAYER_SHELL_VERSION "1.0.0"
    CACHE STRING "Version embedded in the layer-shell consumer")

project(
    vivid-consumer-layer-shell
    VERSION ${VIVID_LAYER_SHELL_VERSION}
    LANGUAGES C
)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)

include(GNUInstallDirs)

find_package(PkgConfig REQUIRED)
find_program(WAYLAND_SCANNER wayland-scanner REQUIRED)

pkg_check_modules(WAYLAND_CLIENT REQUIRED IMPORTED_TARGET wayland-client)
pkg_check_modules(WAYLAND_CURSOR REQUIRED IMPORTED_TARGET wayland-cursor)
pkg_check_modules(WAYLAND_EGL REQUIRED IMPORTED_TARGET wayland-egl)
pkg_check_modules(WAYLAND_PROTOCOLS REQUIRED wayland-protocols)

pkg_get_variable(WAYLAND_PROTOCOLS_DIR wayland-protocols pkgdatadir)
if(NOT WAYLAND_PROTOCOLS_DIR)
    message(FATAL_ERROR "Could not resolve wayland-protocols pkgdatadir")
endif()

include(../common/client/vivid_client.cmake)

set(WAYLAND_GEN_DIR "${CMAKE_CURRENT_BINARY_DIR}/wayland-protocols")
file(MAKE_DIRECTORY "${WAYLAND_GEN_DIR}")

function(vivid_wayland_protocol xml_path basename)
    add_custom_command(
        OUTPUT
            "${WAYLAND_GEN_DIR}/${basename}-protocol.h"
            "${WAYLAND_GEN_DIR}/${basename}-protocol.c"
        COMMAND ${WAYLAND_SCANNER} client-header "${xml_path}"
                "${WAYLAND_GEN_DIR}/${basename}-protocol.h"
        COMMAND ${WAYLAND_SCANNER} private-code "${xml_path}"
                "${WAYLAND_GEN_DIR}/${basename}-protocol.c"
        DEPENDS "${xml_path}"
        VERBATIM
    )
endfunction()

vivid_wayland_protocol(
    "${CMAKE_CURRENT_SOURCE_DIR}/protocols/wlr-layer-shell-unstable-v1.xml"
    wlr-layer-shell-unstable-v1)
vivid_wayland_protocol(
    "${WAYLAND_PROTOCOLS_DIR}/unstable/xdg-output/xdg-output-unstable-v1.xml"
    xdg-output-unstable-v1)
vivid_wayland_protocol(
    "${WAYLAND_PROTOCOLS_DIR}/stable/xdg-shell/xdg-shell.xml"
    xdg-shell)
vivid_wayland_protocol(
    "${WAYLAND_PROTOCOLS_DIR}/stable/viewporter/viewporter.xml"
    viewporter)
vivid_wayland_protocol(
    "${WAYLAND_PROTOCOLS_DIR}/staging/fractional-scale/fractional-scale-v1.xml"
    fractional-scale-v1)

set(VIVID_LAYER_SHELL_TARGET vivid-layer-shell-consumer)

add_executable(${VIVID_LAYER_SHELL_TARGET}
    src/vivid_wayland_main.c
    src/vivid_wayland_app.c
    src/vivid_wayland_input.c
    src/vivid_wayland_util.c
    "${WAYLAND_GEN_DIR}/wlr-layer-shell-unstable-v1-protocol.c"
    "${WAYLAND_GEN_DIR}/xdg-output-unstable-v1-protocol.c"
    "${WAYLAND_GEN_DIR}/xdg-shell-protocol.c"
    "${WAYLAND_GEN_DIR}/viewporter-protocol.c"
    "${WAYLAND_GEN_DIR}/fractional-scale-v1-protocol.c"
    "${WAYLAND_GEN_DIR}/wlr-layer-shell-unstable-v1-protocol.h"
    "${WAYLAND_GEN_DIR}/xdg-output-unstable-v1-protocol.h"
    "${WAYLAND_GEN_DIR}/xdg-shell-protocol.h"
    "${WAYLAND_GEN_DIR}/viewporter-protocol.h"
    "${WAYLAND_GEN_DIR}/fractional-scale-v1-protocol.h"
)

target_include_directories(${VIVID_LAYER_SHELL_TARGET} PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
    "${WAYLAND_GEN_DIR}"
)

vivid_add_display_client(${VIVID_LAYER_SHELL_TARGET} layer-shell)
target_compile_definitions(${VIVID_LAYER_SHELL_TARGET} PRIVATE
    VIVID_LAYER_SHELL_VERSION="${PROJECT_VERSION}"
)
if(WAYLAND_PROTOCOLS_VERSION VERSION_GREATER_EQUAL "1.34")
    vivid_wayland_protocol(
        "${WAYLAND_PROTOCOLS_DIR}/stable/linux-dmabuf/linux-dmabuf-v1.xml"
        linux-dmabuf-v1)
    vivid_wayland_protocol(
        "${WAYLAND_PROTOCOLS_DIR}/staging/linux-drm-syncobj/linux-drm-syncobj-v1.xml"
        linux-drm-syncobj-v1)
    target_sources(${VIVID_LAYER_SHELL_TARGET} PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/../common/vivid_wayland_direct.c"
        "${WAYLAND_GEN_DIR}/linux-dmabuf-v1-protocol.c"
        "${WAYLAND_GEN_DIR}/linux-dmabuf-v1-protocol.h"
        "${WAYLAND_GEN_DIR}/linux-drm-syncobj-v1-protocol.c"
        "${WAYLAND_GEN_DIR}/linux-drm-syncobj-v1-protocol.h")
    target_compile_definitions(${VIVID_LAYER_SHELL_TARGET} PRIVATE VIVID_HAVE_WAYLAND_DIRECT=1)
endif()
target_link_libraries(${VIVID_LAYER_SHELL_TARGET} PRIVATE
    PkgConfig::WAYLAND_CLIENT
    PkgConfig::WAYLAND_CURSOR
    PkgConfig::WAYLAND_EGL
)

install(TARGETS ${VIVID_LAYER_SHELL_TARGET} RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
