cmake_minimum_required(VERSION 3.24)

set(VIVID_X11_VERSION "1.0.0" CACHE STRING "Version embedded in the X11 consumer")
project(vivid-consumer-x11 LANGUAGES C)
set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)

include(GNUInstallDirs)
find_package(PkgConfig REQUIRED)
pkg_check_modules(X11 REQUIRED IMPORTED_TARGET x11 xext xrandr>=1.5 xi xcomposite xdamage xfixes)

include(../common/client/vivid_client.cmake)
add_library(vivid_x11 STATIC
    src/vivid_x11_monitors.c
    src/vivid_x11_desktop.c
    src/vivid_x11_icons.c
)
vivid_add_display_client(vivid_x11 x11)
target_include_directories(vivid_x11 PUBLIC src)
target_link_libraries(vivid_x11 PUBLIC PkgConfig::X11)

add_executable(vivid-x11-consumer src/vivid_x11_main.c)
target_compile_definitions(vivid-x11-consumer PRIVATE VIVID_X11_VERSION="${VIVID_X11_VERSION}")
target_link_libraries(vivid-x11-consumer PRIVATE vivid_x11)
install(TARGETS vivid-x11-consumer RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})

option(BUILD_TESTING "Run X11 desktop tests in Xvfb" OFF)
if(BUILD_TESTING)
    enable_testing()
    find_program(XVFB_RUN xvfb-run REQUIRED)
    pkg_check_modules(XTEST REQUIRED IMPORTED_TARGET xtst)
    add_executable(vivid_x11_desktop_test src/tests/vivid_x11_desktop_test.c)
    target_link_libraries(vivid_x11_desktop_test PRIVATE vivid_x11 PkgConfig::XTEST)
    add_test(NAME x11-desktop COMMAND ${XVFB_RUN} -a $<TARGET_FILE:vivid_x11_desktop_test>)
    set_tests_properties(x11-desktop PROPERTIES TIMEOUT 30
        ENVIRONMENT "VIVID_TEST_XVFB=1;XDG_CURRENT_DESKTOP=XFCE;XDG_SESSION_TYPE=x11")
endif()
