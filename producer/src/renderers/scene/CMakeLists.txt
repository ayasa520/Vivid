cmake_minimum_required(VERSION 3.20)
project(VividScene LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)

# Enables the scene renderer's native tests (e.g. wpScene's scene_identity_test);
# run them with `ctest --test-dir producer/.build/direct-run/scene-build`.
include(CTest)

find_package(PkgConfig REQUIRED)
pkg_check_modules(GLIB REQUIRED glib-2.0)
pkg_check_modules(GIO REQUIRED gio-2.0)
pkg_check_modules(GDK_PIXBUF REQUIRED gdk-pixbuf-2.0)
pkg_check_modules(JSON_GLIB REQUIRED json-glib-1.0)
pkg_check_modules(VULKAN REQUIRED vulkan)
pkg_check_modules(LIBDRM REQUIRED libdrm)

set(WESCENE_RENDERER_DIR ${CMAKE_CURRENT_SOURCE_DIR}/../../../third_party/wallpaper-scene-renderer)

add_subdirectory(${WESCENE_RENDERER_DIR}
                 ${CMAKE_CURRENT_BINARY_DIR}/wallpaper-scene-renderer)

add_executable(vivid-scene-renderer
  ../../graphics/vivid_gpu_devices.c
  ../../renderer_host/vivid_renderer_frame_pump.c
  ../../renderer_host/vivid_renderer_host.c
  ../../renderer_host/vivid_renderer_release_timeline.c
  ../../renderer_host/vivid_renderer_transport.c
  ../../renderer_host/vivid_renderer_worker_common.c
  vivid_scene_renderer_main.cpp
  vivid_scene_producer.cpp
)

target_include_directories(vivid-scene-renderer PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}
    ${CMAKE_CURRENT_SOURCE_DIR}/../../graphics
    ${CMAKE_CURRENT_SOURCE_DIR}/../../protocol
    ${CMAKE_CURRENT_SOURCE_DIR}/../../renderer_api
    ${CMAKE_CURRENT_SOURCE_DIR}/../../renderer_host
    ${GLIB_INCLUDE_DIRS}
    ${GIO_INCLUDE_DIRS}
    ${GDK_PIXBUF_INCLUDE_DIRS}
    ${JSON_GLIB_INCLUDE_DIRS}
    ${VULKAN_INCLUDE_DIRS}
    ${LIBDRM_INCLUDE_DIRS}
    ${WESCENE_RENDERER_DIR}/src
    ${WESCENE_RENDERER_DIR}/src/Scene/include
    ${WESCENE_RENDERER_DIR}/src/Vulkan/include
    ${WESCENE_RENDERER_DIR}/src/VulkanRender/include
    ${WESCENE_RENDERER_DIR}/third_party
)

target_compile_options(vivid-scene-renderer PRIVATE
  ${GLIB_CFLAGS_OTHER}
  ${GIO_CFLAGS_OTHER}
  ${GDK_PIXBUF_CFLAGS_OTHER}
  ${JSON_GLIB_CFLAGS_OTHER}
  ${VULKAN_CFLAGS_OTHER}
  ${LIBDRM_CFLAGS_OTHER}
)
target_link_libraries(vivid-scene-renderer PRIVATE
  ${GLIB_LIBRARIES}
  ${GIO_LIBRARIES}
  ${GDK_PIXBUF_LIBRARIES}
  ${JSON_GLIB_LIBRARIES}
  ${VULKAN_LIBRARIES}
  ${LIBDRM_LIBRARIES}
  wescene-renderer
)

set_target_properties(vivid-scene-renderer PROPERTIES
  RUNTIME_OUTPUT_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}/out
  INSTALL_RPATH "$ORIGIN"
  BUILD_WITH_INSTALL_RPATH TRUE
)

# Standalone capture library for the headless golden-frame workflow described in
# .build/investigation/scene-producer-direct-screenshot.md: Python drives the producer C ABI
# directly, waits for each frame's acquire fence, and reads the host-visible DMA-BUF plane.
# This is the pixel-level regression check for renderer refactors; parse-level tests cannot
# see a wrong draw route, but a frame diff can.
option(VIVID_BUILD_SCENE_CAPTURE "Build the standalone scene producer capture library" OFF)
if(VIVID_BUILD_SCENE_CAPTURE AND CMAKE_BUILD_TYPE STREQUAL "Debug")
  add_library(VividScene SHARED
    ../../graphics/vivid_gpu_devices.c
    vivid_scene_producer.cpp
  )
  target_include_directories(VividScene PRIVATE
      ${CMAKE_CURRENT_SOURCE_DIR}
      ${CMAKE_CURRENT_SOURCE_DIR}/../../graphics
      ${CMAKE_CURRENT_SOURCE_DIR}/../../protocol
      ${CMAKE_CURRENT_SOURCE_DIR}/../../renderer_api
      ${CMAKE_CURRENT_SOURCE_DIR}/../../renderer_host
      ${GLIB_INCLUDE_DIRS}
      ${GIO_INCLUDE_DIRS}
      ${GDK_PIXBUF_INCLUDE_DIRS}
      ${JSON_GLIB_INCLUDE_DIRS}
      ${VULKAN_INCLUDE_DIRS}
      ${LIBDRM_INCLUDE_DIRS}
      ${WESCENE_RENDERER_DIR}/src
      ${WESCENE_RENDERER_DIR}/src/Scene/include
      ${WESCENE_RENDERER_DIR}/src/Vulkan/include
      ${WESCENE_RENDERER_DIR}/src/VulkanRender/include
      ${WESCENE_RENDERER_DIR}/third_party
  )
  target_compile_options(VividScene PRIVATE
    ${GLIB_CFLAGS_OTHER}
    ${GIO_CFLAGS_OTHER}
    ${GDK_PIXBUF_CFLAGS_OTHER}
    ${JSON_GLIB_CFLAGS_OTHER}
    ${VULKAN_CFLAGS_OTHER}
    ${LIBDRM_CFLAGS_OTHER}
  )
  target_link_libraries(VividScene PRIVATE
    ${GLIB_LIBRARIES}
    ${GIO_LIBRARIES}
    ${GDK_PIXBUF_LIBRARIES}
    ${JSON_GLIB_LIBRARIES}
    ${VULKAN_LIBRARIES}
    ${LIBDRM_LIBRARIES}
    wescene-renderer
  )
  # Golden loads this library directly from the build tree. Keep CMake's
  # runtime paths to staged dependencies such as DXC. Only the packaged
  # worker gets a copy of libdxcompiler.so beside its executable.
  set_target_properties(VividScene PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}/out
    OUTPUT_NAME VividScene
    BUILD_RPATH "$ORIGIN"
    BUILD_RPATH_USE_ORIGIN TRUE
  )

  if(BUILD_TESTING AND NOT CMAKE_CROSSCOMPILING)
    find_package(Python3 REQUIRED COMPONENTS Interpreter)
    add_test(NAME golden_capture_settings
      COMMAND "${Python3_EXECUTABLE}" -B
              "${CMAKE_CURRENT_SOURCE_DIR}/../../../../tools/producer/golden/test_capture_settings.py"
    )
    # Compare the host Python layout with the capture library's native ABI
    # without enumerating a GPU or passing an unchecked buffer to C.
    add_test(NAME golden_gpu_abi
      COMMAND "${Python3_EXECUTABLE}" -B
              "${CMAKE_CURRENT_SOURCE_DIR}/../../../../tools/producer/golden/check_gpu_abi.py"
              "$<TARGET_FILE:VividScene>" "${CMAKE_C_COMPILER}"
              "-I${CMAKE_CURRENT_SOURCE_DIR}/../../graphics" ${GLIB_CFLAGS}
    )
  endif()
endif()
