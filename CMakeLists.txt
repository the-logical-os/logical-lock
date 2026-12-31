cmake_minimum_required(VERSION 3.20)
project(logical-lock VERSION 3.0.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

include(GNUInstallDirs)
include(CTest)

option(LOGICAL_LOCK_DEV_STUB_PAM
       "INSECURE: replace PAM with a hard-coded test password (development only)" OFF)
option(LOGICAL_LOCK_BUILD_SETTINGS_PLUGIN
       "Build native logical-settings advanced clock preset picker plugin" ON)

find_package(PkgConfig REQUIRED)
find_package(Threads REQUIRED)
pkg_check_modules(WAYLAND_CLIENT REQUIRED IMPORTED_TARGET wayland-client)
pkg_check_modules(WAYLAND_CURSOR REQUIRED IMPORTED_TARGET wayland-cursor)
pkg_check_modules(WAYLAND_EGL REQUIRED IMPORTED_TARGET wayland-egl)
pkg_check_modules(EGL REQUIRED IMPORTED_TARGET egl)
pkg_check_modules(GLES REQUIRED IMPORTED_TARGET glesv2)
pkg_check_modules(XKBCOMMON REQUIRED IMPORTED_TARGET xkbcommon)
pkg_check_modules(CAIRO REQUIRED IMPORTED_TARGET cairo)
pkg_check_modules(PANGOCAIRO REQUIRED IMPORTED_TARGET pangocairo)
pkg_check_modules(GDK_PIXBUF REQUIRED IMPORTED_TARGET gdk-pixbuf-2.0)
pkg_check_modules(LIBRSVG REQUIRED IMPORTED_TARGET librsvg-2.0)
pkg_check_modules(LIBSYSTEMD REQUIRED IMPORTED_TARGET libsystemd)

if(LOGICAL_LOCK_DEV_STUB_PAM)
    message(WARNING "logical-lock: INSECURE development build, PAM is replaced by a stub password")
else()
    find_path(PAM_INCLUDE_DIR security/pam_appl.h)
    find_library(PAM_LIBRARY pam)
    if(NOT PAM_INCLUDE_DIR OR NOT PAM_LIBRARY)
        message(FATAL_ERROR "libpam headers not found. Install pam-devel (Fedora) "
                            "or configure with -DLOGICAL_LOCK_DEV_STUB_PAM=ON for UI development only.")
    endif()
endif()

option(LOGICAL_USE_INSTALLED_DEPS "Prefer installed logical-* packages over sibling source trees" OFF)
if(NOT TARGET logical-toolkit::core)
    if(NOT LOGICAL_USE_INSTALLED_DEPS AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/../logical-toolkit/CMakeLists.txt")
        add_subdirectory("${CMAKE_CURRENT_SOURCE_DIR}/../logical-toolkit"
                         "${CMAKE_CURRENT_BINARY_DIR}/_deps/logical-toolkit"
                         EXCLUDE_FROM_ALL)
    else()
        find_package(logical-toolkit 3 CONFIG REQUIRED)
    endif()
endif()

find_program(WAYLAND_SCANNER wayland-scanner REQUIRED)
pkg_get_variable(WAYLAND_PROTOCOLS_DIR wayland-protocols pkgdatadir)

set(GEN_DIR "${CMAKE_CURRENT_BINARY_DIR}/generated")
file(MAKE_DIRECTORY "${GEN_DIR}")

# Prefer the system wayland-protocols copy; fall back to a vendored XML in protocols/.
set(LOCK_XML "")
file(GLOB _SYS_XML "${WAYLAND_PROTOCOLS_DIR}/*/ext-session-lock/ext-session-lock-v1.xml")
if(_SYS_XML)
    list(GET _SYS_XML 0 LOCK_XML)
elseif(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/protocols/ext-session-lock-v1.xml")
    set(LOCK_XML "${CMAKE_CURRENT_SOURCE_DIR}/protocols/ext-session-lock-v1.xml")
else()
    message(FATAL_ERROR "ext-session-lock-v1.xml not found (install wayland-protocols-devel)")
endif()
message(STATUS "ext-session-lock-v1: ${LOCK_XML}")

add_custom_command(
    OUTPUT "${GEN_DIR}/ext-session-lock-v1-client-protocol.h"
           "${GEN_DIR}/ext-session-lock-v1-protocol.c"
    COMMAND "${WAYLAND_SCANNER}" client-header "${LOCK_XML}" "${GEN_DIR}/ext-session-lock-v1-client-protocol.h"
    COMMAND "${WAYLAND_SCANNER}" private-code "${LOCK_XML}" "${GEN_DIR}/ext-session-lock-v1-protocol.c"
    DEPENDS "${LOCK_XML}"
    COMMENT "Generating ext-session-lock-v1 bindings")

set(SCREENCOPY_XML "${LOGICAL_TOOLKIT_PROTOCOLS_DIR}/wlr-screencopy-unstable-v1.xml")
if(NOT EXISTS "${SCREENCOPY_XML}")
    set(SCREENCOPY_XML "${CMAKE_CURRENT_SOURCE_DIR}/protocols/wlr-screencopy-unstable-v1.xml")
endif()
if(NOT EXISTS "${SCREENCOPY_XML}")
    message(FATAL_ERROR "wlr-screencopy-unstable-v1.xml missing")
endif()
add_custom_command(
    OUTPUT "${GEN_DIR}/wlr-screencopy-unstable-v1-client-protocol.h"
           "${GEN_DIR}/wlr-screencopy-unstable-v1-protocol.c"
    COMMAND "${WAYLAND_SCANNER}" client-header "${SCREENCOPY_XML}" "${GEN_DIR}/wlr-screencopy-unstable-v1-client-protocol.h"
    COMMAND "${WAYLAND_SCANNER}" private-code "${SCREENCOPY_XML}" "${GEN_DIR}/wlr-screencopy-unstable-v1-protocol.c"
    DEPENDS "${SCREENCOPY_XML}"
    COMMENT "Generating wlr-screencopy-unstable-v1 bindings")

set(XDG_SHELL_XML "${WAYLAND_PROTOCOLS_DIR}/stable/xdg-shell/xdg-shell.xml")
if(NOT EXISTS "${XDG_SHELL_XML}")
    message(FATAL_ERROR "xdg-shell.xml not found (required by wlr-layer-shell-unstable-v1)")
endif()
add_custom_command(
    OUTPUT "${GEN_DIR}/xdg-shell-client-protocol.h"
           "${GEN_DIR}/xdg-shell-protocol.c"
    COMMAND "${WAYLAND_SCANNER}" client-header "${XDG_SHELL_XML}" "${GEN_DIR}/xdg-shell-client-protocol.h"
    COMMAND "${WAYLAND_SCANNER}" private-code "${XDG_SHELL_XML}" "${GEN_DIR}/xdg-shell-protocol.c"
    DEPENDS "${XDG_SHELL_XML}"
    COMMENT "Generating xdg-shell bindings")

set(LAYER_SHELL_XML "${LOGICAL_TOOLKIT_PROTOCOLS_DIR}/wlr-layer-shell-unstable-v1.xml")
if(NOT EXISTS "${LAYER_SHELL_XML}")
    set(LAYER_SHELL_XML "${CMAKE_CURRENT_SOURCE_DIR}/protocols/wlr-layer-shell-unstable-v1.xml")
endif()
if(NOT EXISTS "${LAYER_SHELL_XML}")
    message(FATAL_ERROR "wlr-layer-shell-unstable-v1.xml missing")
endif()
add_custom_command(
    OUTPUT "${GEN_DIR}/wlr-layer-shell-unstable-v1-client-protocol.h"
           "${GEN_DIR}/wlr-layer-shell-unstable-v1-protocol.c"
    COMMAND "${WAYLAND_SCANNER}" client-header "${LAYER_SHELL_XML}" "${GEN_DIR}/wlr-layer-shell-unstable-v1-client-protocol.h"
    COMMAND "${WAYLAND_SCANNER}" private-code "${LAYER_SHELL_XML}" "${GEN_DIR}/wlr-layer-shell-unstable-v1-protocol.c"
    DEPENDS "${LAYER_SHELL_XML}"
    COMMENT "Generating wlr-layer-shell-unstable-v1 bindings")

set(OPTIONAL_PROTO_SOURCES "")
set(HAS_FRACTIONAL_SCALE OFF)
set(VIEWPORTER_XML "${WAYLAND_PROTOCOLS_DIR}/stable/viewporter/viewporter.xml")
set(FRAC_XML "${WAYLAND_PROTOCOLS_DIR}/staging/fractional-scale/fractional-scale-v1.xml")
if(EXISTS "${VIEWPORTER_XML}" AND EXISTS "${FRAC_XML}")
    add_custom_command(
        OUTPUT "${GEN_DIR}/viewporter-client-protocol.h"
               "${GEN_DIR}/viewporter-protocol.c"
        COMMAND "${WAYLAND_SCANNER}" client-header "${VIEWPORTER_XML}" "${GEN_DIR}/viewporter-client-protocol.h"
        COMMAND "${WAYLAND_SCANNER}" private-code "${VIEWPORTER_XML}" "${GEN_DIR}/viewporter-protocol.c"
        DEPENDS "${VIEWPORTER_XML}"
        COMMENT "Generating viewporter bindings")
    add_custom_command(
        OUTPUT "${GEN_DIR}/fractional-scale-v1-client-protocol.h"
               "${GEN_DIR}/fractional-scale-v1-protocol.c"
        COMMAND "${WAYLAND_SCANNER}" client-header "${FRAC_XML}" "${GEN_DIR}/fractional-scale-v1-client-protocol.h"
        COMMAND "${WAYLAND_SCANNER}" private-code "${FRAC_XML}" "${GEN_DIR}/fractional-scale-v1-protocol.c"
        DEPENDS "${FRAC_XML}"
        COMMENT "Generating fractional-scale-v1 bindings")
    list(APPEND OPTIONAL_PROTO_SOURCES
        "${GEN_DIR}/viewporter-protocol.c"
        "${GEN_DIR}/viewporter-client-protocol.h"
        "${GEN_DIR}/fractional-scale-v1-protocol.c"
        "${GEN_DIR}/fractional-scale-v1-client-protocol.h")
    set(HAS_FRACTIONAL_SCALE ON)
    message(STATUS "fractional-scale-v1 + viewporter: enabled")
else()
    message(STATUS "fractional-scale-v1 + viewporter: unavailable, using integer wl_output scale")
endif()

set(HAS_CURSOR_SHAPE OFF)
set(CURSOR_SHAPE_XML "${WAYLAND_PROTOCOLS_DIR}/staging/cursor-shape/cursor-shape-v1.xml")
set(TABLET_XML "${WAYLAND_PROTOCOLS_DIR}/unstable/tablet/tablet-unstable-v2.xml")
if(EXISTS "${CURSOR_SHAPE_XML}" AND EXISTS "${TABLET_XML}")
    add_custom_command(
        OUTPUT "${GEN_DIR}/cursor-shape-v1-client-protocol.h"
               "${GEN_DIR}/cursor-shape-v1-protocol.c"
        COMMAND "${WAYLAND_SCANNER}" client-header "${CURSOR_SHAPE_XML}" "${GEN_DIR}/cursor-shape-v1-client-protocol.h"
        COMMAND "${WAYLAND_SCANNER}" private-code "${CURSOR_SHAPE_XML}" "${GEN_DIR}/cursor-shape-v1-protocol.c"
        DEPENDS "${CURSOR_SHAPE_XML}"
        COMMENT "Generating cursor-shape-v1 bindings")
    add_custom_command(
        OUTPUT "${GEN_DIR}/tablet-unstable-v2-client-protocol.h"
               "${GEN_DIR}/tablet-unstable-v2-protocol.c"
        COMMAND "${WAYLAND_SCANNER}" client-header "${TABLET_XML}" "${GEN_DIR}/tablet-unstable-v2-client-protocol.h"
        COMMAND "${WAYLAND_SCANNER}" private-code "${TABLET_XML}" "${GEN_DIR}/tablet-unstable-v2-protocol.c"
        DEPENDS "${TABLET_XML}"
        COMMENT "Generating tablet-unstable-v2 bindings")
    list(APPEND OPTIONAL_PROTO_SOURCES
        "${GEN_DIR}/cursor-shape-v1-protocol.c"
        "${GEN_DIR}/cursor-shape-v1-client-protocol.h"
        "${GEN_DIR}/tablet-unstable-v2-protocol.c"
        "${GEN_DIR}/tablet-unstable-v2-client-protocol.h")
    set(HAS_CURSOR_SHAPE ON)
    message(STATUS "cursor-shape-v1 + tablet-unstable-v2: enabled")
else()
    message(STATUS "cursor-shape-v1: unavailable, using env-aware wl_cursor fallback")
endif()

set(WARN -Wall -Wextra -Wpedantic -Wno-unused-parameter)

# Pure logic (no Wayland / GL): config, palette, springs, scene state machine, shapes.
add_library(logical_lock_core STATIC
    src/clock_presets.cpp
    src/config.cpp
    src/hypr_windows.cpp
    src/scene.cpp
    src/shapes.cpp
    src/layout.cpp
    src/notifications.cpp)
set_target_properties(logical_lock_core PROPERTIES POSITION_INDEPENDENT_CODE ON)
target_include_directories(logical_lock_core PUBLIC src)
target_compile_options(logical_lock_core PRIVATE ${WARN})

add_executable(logical-lock
    "${GEN_DIR}/ext-session-lock-v1-protocol.c"
    "${GEN_DIR}/ext-session-lock-v1-client-protocol.h"
    "${GEN_DIR}/wlr-screencopy-unstable-v1-protocol.c"
    "${GEN_DIR}/wlr-screencopy-unstable-v1-client-protocol.h"
    "${GEN_DIR}/xdg-shell-protocol.c"
    "${GEN_DIR}/xdg-shell-client-protocol.h"
    "${GEN_DIR}/wlr-layer-shell-unstable-v1-protocol.c"
    "${GEN_DIR}/wlr-layer-shell-unstable-v1-client-protocol.h"
    ${OPTIONAL_PROTO_SOURCES}
    src/gl_util.cpp
    src/text_raster.cpp
    src/icon_raster.cpp
    src/renderer.cpp
    src/screencopy.cpp
    src/cursor_manager.cpp
    src/panel_handoff.cpp
    src/power_actions.cpp
    src/pam_auth.cpp
    src/app.cpp
    src/main.cpp)
target_include_directories(logical-lock PRIVATE src "${GEN_DIR}")
target_compile_definitions(logical-lock PRIVATE LOGICAL_LOCK_VERSION="${PROJECT_VERSION}")
target_compile_options(logical-lock PRIVATE $<$<COMPILE_LANGUAGE:CXX>:${WARN}>)
if(HAS_FRACTIONAL_SCALE)
    target_compile_definitions(logical-lock PRIVATE HAVE_FRACTIONAL_SCALE=1)
endif()
if(HAS_CURSOR_SHAPE)
    target_compile_definitions(logical-lock PRIVATE HAVE_CURSOR_SHAPE=1)
endif()
target_link_libraries(logical-lock PRIVATE
    logical_lock_core
    PkgConfig::WAYLAND_CLIENT PkgConfig::WAYLAND_CURSOR PkgConfig::WAYLAND_EGL
    PkgConfig::EGL PkgConfig::GLES
    PkgConfig::XKBCOMMON PkgConfig::CAIRO PkgConfig::PANGOCAIRO PkgConfig::GDK_PIXBUF
    PkgConfig::LIBRSVG
    PkgConfig::LIBSYSTEMD
    Threads::Threads)
if(LOGICAL_LOCK_DEV_STUB_PAM)
    target_compile_definitions(logical-lock PRIVATE LOGICAL_LOCK_DEV_STUB_PAM=1)
else()
    target_include_directories(logical-lock PRIVATE "${PAM_INCLUDE_DIR}")
    target_link_libraries(logical-lock PRIVATE "${PAM_LIBRARY}")
endif()

install(TARGETS logical-lock RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
install(FILES data/40-logical-lock.json
        DESTINATION /etc/logical-settings.d)
install(FILES data/pam.d/logical-lock
        DESTINATION /etc/pam.d)

if(LOGICAL_LOCK_BUILD_SETTINGS_PLUGIN)
    set(LSET_PLUGIN_INCLUDE "")
    if(NOT LOGICAL_USE_INSTALLED_DEPS AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/../logical-settings/include/logical-settings/PluginAPI.hpp")
        set(LSET_PLUGIN_INCLUDE "${CMAKE_CURRENT_SOURCE_DIR}/../logical-settings/include")
    else()
        find_package(logical-settings CONFIG REQUIRED)
    endif()
    add_library(logical-lock-clock-picker SHARED src/settings_clock_picker.cpp)
    set_target_properties(logical-lock-clock-picker PROPERTIES PREFIX "")
    target_include_directories(logical-lock-clock-picker PRIVATE src ${LSET_PLUGIN_INCLUDE})
    target_compile_options(logical-lock-clock-picker PRIVATE ${WARN})
    target_link_libraries(logical-lock-clock-picker PRIVATE
        logical_lock_core
        logical-toolkit::ui
        PkgConfig::CAIRO
        PkgConfig::PANGOCAIRO)
    if(NOT LSET_PLUGIN_INCLUDE AND TARGET logical-settings::plugin-api)
        target_link_libraries(logical-lock-clock-picker PRIVATE logical-settings::plugin-api)
    endif()
    install(TARGETS logical-lock-clock-picker
            LIBRARY DESTINATION "${CMAKE_INSTALL_LIBDIR}/logical-settings/plugins")
endif()

if(BUILD_TESTING)
    add_executable(test_core tests/test_core.cpp)
    target_compile_options(test_core PRIVATE ${WARN})
    target_link_libraries(test_core PRIVATE logical_lock_core)
    add_test(NAME test_core COMMAND test_core)

    add_executable(test_render_snapshot
        tests/test_render_snapshot.cpp
        src/gl_util.cpp
        src/text_raster.cpp
        src/icon_raster.cpp
        src/renderer.cpp)
    target_include_directories(test_render_snapshot PRIVATE src)
    target_compile_definitions(test_render_snapshot PRIVATE
        LOGICAL_LOCK_SNAPSHOT_DIR="${CMAKE_CURRENT_BINARY_DIR}/snapshots")
    target_compile_options(test_render_snapshot PRIVATE ${WARN})
    target_link_libraries(test_render_snapshot PRIVATE
        logical_lock_core
        PkgConfig::WAYLAND_EGL
        PkgConfig::EGL
        PkgConfig::GLES
        PkgConfig::CAIRO
        PkgConfig::PANGOCAIRO
        PkgConfig::GDK_PIXBUF
        PkgConfig::LIBRSVG)
    add_test(NAME test_render_snapshot COMMAND test_render_snapshot)

    if(LOGICAL_LOCK_BUILD_SETTINGS_PLUGIN)
        add_executable(test_clock_picker tests/test_clock_picker.cpp)
        target_include_directories(test_clock_picker PRIVATE src ${LSET_PLUGIN_INCLUDE})
        target_compile_options(test_clock_picker PRIVATE ${WARN})
        target_link_libraries(test_clock_picker PRIVATE
            logical-toolkit::ui
            PkgConfig::CAIRO
            ${CMAKE_DL_LIBS})
        if(NOT LSET_PLUGIN_INCLUDE AND TARGET logical-settings::plugin-api)
            target_link_libraries(test_clock_picker PRIVATE logical-settings::plugin-api)
        endif()
        add_dependencies(test_clock_picker logical-lock-clock-picker)
        add_test(NAME test_clock_picker
                 COMMAND test_clock_picker "$<TARGET_FILE:logical-lock-clock-picker>")
    endif()
endif()
