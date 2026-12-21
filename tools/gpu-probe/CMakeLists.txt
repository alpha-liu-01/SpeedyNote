# Ceiling probe (R3 Task 2.3). Not shipped. See main.cpp.
cmake_minimum_required(VERSION 3.21)
project(sn-gpu-probe LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(QT_NO_PRIVATE_MODULE_WARNING ON)

find_package(Qt6 6.7 REQUIRED COMPONENTS Widgets GuiPrivate ShaderTools)
find_package(Qt6 QUIET COMPONENTS CanvasPainter)

qt_add_executable(sn-gpu-probe main.cpp)
qt_add_shaders(sn-gpu-probe "probe_shaders" PREFIX "/" FILES quad.vert quad.frag ink.vert ink.frag)
target_link_libraries(sn-gpu-probe PRIVATE Qt6::Widgets Qt6::GuiPrivate)

if(TARGET Qt6::CanvasPainter)
    target_link_libraries(sn-gpu-probe PRIVATE Qt6::CanvasPainter)
    target_compile_definitions(sn-gpu-probe PRIVATE PROBE_HAVE_CANVAS_PAINTER)
    if(COMMAND qt_add_custom_brush_shaders)
        qt_add_custom_brush_shaders(sn-gpu-probe "probe_brush" PREFIX "/" FILES flat.frag)
    else()  # its name in Qt 6.11
        qc_add_shaders(sn-gpu-probe "probe_brush" PREFIX "/" FILES flat.frag)
    endif()
    message(STATUS "Canvas Painter modes: enabled")
endif()

# Shown frames from Wayland wp_presentation (same helper as --bench-pan).
if(UNIX AND NOT APPLE AND NOT ANDROID)
    find_package(PkgConfig QUIET)
    if(PkgConfig_FOUND)
        pkg_check_modules(WAYLAND_CLIENT QUIET wayland-client)
    endif()
    find_program(WAYLAND_SCANNER wayland-scanner)
    find_file(PRESENTATION_XML presentation-time.xml
              PATHS /usr/share/wayland-protocols/stable/presentation-time)
    if(WAYLAND_CLIENT_FOUND AND WAYLAND_SCANNER AND PRESENTATION_XML)
        set(_wp "${CMAKE_CURRENT_BINARY_DIR}/wp")
        file(MAKE_DIRECTORY "${_wp}")
        add_custom_command(
            OUTPUT "${_wp}/presentation-time-client-protocol.h" "${_wp}/presentation-time-protocol.c"
            COMMAND ${WAYLAND_SCANNER} client-header "${PRESENTATION_XML}" "${_wp}/presentation-time-client-protocol.h"
            COMMAND ${WAYLAND_SCANNER} private-code "${PRESENTATION_XML}" "${_wp}/presentation-time-protocol.c"
            DEPENDS "${PRESENTATION_XML}")
        target_sources(sn-gpu-probe PRIVATE
            ${CMAKE_CURRENT_SOURCE_DIR}/../../source/bench/WaylandPresentation.cpp
            "${_wp}/presentation-time-client-protocol.h" "${_wp}/presentation-time-protocol.c")
        target_include_directories(sn-gpu-probe PRIVATE "${_wp}"
            ${CMAKE_CURRENT_SOURCE_DIR}/../../source/bench ${WAYLAND_CLIENT_INCLUDE_DIRS})
        target_link_libraries(sn-gpu-probe PRIVATE ${WAYLAND_CLIENT_LIBRARIES})
        target_compile_definitions(sn-gpu-probe PRIVATE SPEEDYNOTE_BENCH_WAYLAND)
        message(STATUS "Wayland presentation feedback: enabled")
    else()
        target_include_directories(sn-gpu-probe PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../../source/bench)
    endif()
else()
    target_include_directories(sn-gpu-probe PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../../source/bench)
endif()
