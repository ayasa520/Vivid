# Shared by the standalone X11 and Wayland display-v1 clients.
pkg_check_modules(EGL REQUIRED IMPORTED_TARGET egl)
pkg_check_modules(DRM REQUIRED IMPORTED_TARGET libdrm)
pkg_check_modules(GLESV2 REQUIRED IMPORTED_TARGET glesv2)
pkg_check_modules(JSONC REQUIRED IMPORTED_TARGET json-c)
pkg_check_modules(GBM IMPORTED_TARGET gbm)

set(VIVID_GNOME_CONSUMER_DIR "${CMAKE_CURRENT_LIST_DIR}/../../gnome")
set(VIVID_PROTOCOL_DIR "${VIVID_GNOME_CONSUMER_DIR}/src/protocol")
set(VIVID_REPO_ROOT "${CMAKE_CURRENT_LIST_DIR}/../../..")
set(VIVID_PROTOCOL_GEN "${VIVID_REPO_ROOT}/tools/protocol_gen.sh")
set(VIVID_PROTOCOL_SPEC "${VIVID_REPO_ROOT}/producer/src/protocol/vivid_display_v1.toml")
set(VIVID_PROTOCOL_GEN_PY "${VIVID_REPO_ROOT}/producer/src/protocol/protocol_gen.py")
set(VIVID_PROTOCOL_CHECK_STAMP "${CMAKE_CURRENT_BINARY_DIR}/vivid_protocol_check.stamp")
set(VIVID_PROTOCOL_GENERATED
    "${VIVID_REPO_ROOT}/producer/src/protocol/vivid_display_protocol_ids.h"
    "${VIVID_PROTOCOL_DIR}/vivid_display_protocol_ids.h"
    "${VIVID_GNOME_CONSUMER_DIR}/extension/shell/helper/protocol-constants.js"
    "${VIVID_REPO_ROOT}/consumer/kde/src/qml_module/vivid_protocol_constants.hpp"
    "${VIVID_REPO_ROOT}/consumer/kde/src/qml_module/vivid_protocol_cpp.hpp"
    "${VIVID_REPO_ROOT}/producer/src/webui/vivid_protocol_constants.py"
    "${VIVID_REPO_ROOT}/producer/src/webui/vivid_protocol_codec.py"
    "${VIVID_REPO_ROOT}/producer/src/webui/vivid_protocol_meta.py"
    "${VIVID_GNOME_CONSUMER_DIR}/extension/shell/helper/protocol-codec.js"
    "${VIVID_GNOME_CONSUMER_DIR}/extension/shell/helper/protocol-meta.js"
    "${VIVID_REPO_ROOT}/consumer/kde/src/qml_module/vivid_protocol_meta.hpp"
    "${VIVID_REPO_ROOT}/producer/src/protocol/vivid_display_protocol_json.h"
    "${VIVID_PROTOCOL_DIR}/vivid_display_protocol_json.h"
    "${VIVID_GNOME_CONSUMER_DIR}/extension/shell/helper/protocol-json-fields.js"
    "${VIVID_REPO_ROOT}/consumer/kde/src/qml_module/vivid_protocol_json_fields.hpp"
    "${VIVID_REPO_ROOT}/producer/src/webui/vivid_protocol_json_fields.py"
    "${VIVID_REPO_ROOT}/producer/src/webui/vivid_protocol_config_keys.py"
    "${VIVID_REPO_ROOT}/producer/src/daemon/vivid_producer_config_schema.h"
    "${VIVID_REPO_ROOT}/producer/src/protocol/vivid_display_protocol.h"
    "${VIVID_PROTOCOL_DIR}/vivid_display_protocol.h"
    "${VIVID_REPO_ROOT}/producer/src/protocol/vivid_display_codec.c"
    "${VIVID_PROTOCOL_DIR}/vivid_display_codec.c"
    "${VIVID_REPO_ROOT}/docs/protocols-reference.md"
)

add_custom_command(
    OUTPUT ${VIVID_PROTOCOL_CHECK_STAMP}
    COMMAND ${VIVID_PROTOCOL_GEN} --check
    COMMAND ${CMAKE_COMMAND} -E touch ${VIVID_PROTOCOL_CHECK_STAMP}
    DEPENDS
        ${VIVID_PROTOCOL_SPEC}
        ${VIVID_PROTOCOL_GEN_PY}
        ${VIVID_PROTOCOL_GEN}
        ${VIVID_PROTOCOL_GENERATED}
    COMMENT "Checking generated protocol bindings are in sync"
    VERBATIM
)
add_custom_target(vivid_protocol_check DEPENDS ${VIVID_PROTOCOL_CHECK_STAMP})

add_library(vivid_display_protocol STATIC
    "${VIVID_PROTOCOL_DIR}/vivid_display_codec.c"
)
target_include_directories(vivid_display_protocol PUBLIC "${VIVID_PROTOCOL_DIR}")
target_compile_options(vivid_display_protocol PRIVATE -Wall -Wextra -Wpedantic)
add_dependencies(vivid_display_protocol vivid_protocol_check)

function(vivid_add_display_client target desktop)
    set(client_dir "${CMAKE_CURRENT_FUNCTION_LIST_DIR}")
    target_sources(${target} PRIVATE
        "${client_dir}/vivid_client.c"
        "${client_dir}/vivid_client_egl.c"
        "${client_dir}/vivid_client_drm.c"
        "${client_dir}/vivid_client_util.c"
        "${client_dir}/../vivid_drm_sync.c"
        "${client_dir}/../vivid_gbm.c"
        "${client_dir}/../vivid_egl_dmabuf.c"
    )
    target_include_directories(${target} PUBLIC "${client_dir}" "${client_dir}/..")
    target_compile_definitions(${target} PUBLIC VIVID_CLIENT_NAME="${desktop}")
    target_compile_options(${target} PUBLIC -Wall -Wextra -Wpedantic)
    if(GBM_FOUND)
        target_compile_definitions(${target} PRIVATE VIVID_HAVE_GBM=1)
        target_link_libraries(${target} PRIVATE PkgConfig::GBM)
    endif()
    target_link_libraries(${target} PUBLIC
        vivid_display_protocol PkgConfig::EGL PkgConfig::DRM
        PkgConfig::GLESV2 PkgConfig::JSONC m
    )
    target_link_options(${target} PUBLIC -Wl,--as-needed)
    add_dependencies(${target} vivid_protocol_check)
endfunction()
