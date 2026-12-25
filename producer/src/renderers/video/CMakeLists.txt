cmake_minimum_required(VERSION 3.14)
project(VividVideo LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)

add_subdirectory(../../../third_party/wallpaper-scene-renderer/src/Video wpVideo)
find_package(PkgConfig REQUIRED)
pkg_check_modules(GSTREAMER_ALLOCATORS REQUIRED gstreamer-allocators-1.0)
pkg_check_modules(GSTREAMER_VA REQUIRED gstreamer-va-1.0)
pkg_check_modules(LIBDRM REQUIRED libdrm)
pkg_check_modules(LIBVA REQUIRED libva libva-drm)
pkg_check_modules(VULKAN REQUIRED vulkan)

pkg_check_modules(JSON_GLIB REQUIRED json-glib-1.0)

add_executable(vivid-video-renderer
  ../../graphics/vivid_gpu_devices.c
  ../../graphics/vivid_vulkan_dmabuf_import.c
  ../../graphics/vivid_vulkan_transfer.cpp
  ../../renderer_host/vivid_renderer_frame_pump.c
  ../../renderer_host/vivid_renderer_host.c
  ../../renderer_host/vivid_renderer_release_timeline.c
  ../../renderer_host/vivid_renderer_transport.c
  ../../renderer_host/vivid_renderer_worker_common.c
  vivid_video_renderer_main.cpp
  vivid_video_producer.cpp
  vivid_video_vulkan_backend.cpp
)

target_include_directories(vivid-video-renderer PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}
    ${CMAKE_CURRENT_SOURCE_DIR}/../../graphics
    ${CMAKE_CURRENT_SOURCE_DIR}/../../protocol
    ${CMAKE_CURRENT_SOURCE_DIR}/../../renderer_api
    ${CMAKE_CURRENT_SOURCE_DIR}/../../renderer_host
    ${JSON_GLIB_INCLUDE_DIRS}
    ${GSTREAMER_ALLOCATORS_INCLUDE_DIRS}
    ${GSTREAMER_VA_INCLUDE_DIRS}
    ${LIBDRM_INCLUDE_DIRS}
    ${LIBVA_INCLUDE_DIRS}
    ${VULKAN_INCLUDE_DIRS}
)

target_compile_options(vivid-video-renderer PRIVATE
  ${JSON_GLIB_CFLAGS_OTHER}
  ${GSTREAMER_ALLOCATORS_CFLAGS_OTHER}
  ${GSTREAMER_VA_CFLAGS_OTHER}
  ${LIBDRM_CFLAGS_OTHER}
  ${LIBVA_CFLAGS_OTHER}
  ${VULKAN_CFLAGS_OTHER}
)

target_compile_definitions(vivid-video-renderer PRIVATE
  GST_USE_UNSTABLE_API
)

target_link_libraries(vivid-video-renderer PRIVATE
  wpVideo
  ${JSON_GLIB_LIBRARIES}
  ${GSTREAMER_ALLOCATORS_LIBRARIES}
  ${GSTREAMER_VA_LIBRARIES}
  ${LIBDRM_LIBRARIES}
  ${LIBVA_LIBRARIES}
  ${VULKAN_LIBRARIES}
)

set_target_properties(vivid-video-renderer PROPERTIES
  RUNTIME_OUTPUT_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}/out
  INSTALL_RPATH "$ORIGIN"
  BUILD_WITH_INSTALL_RPATH TRUE
)
