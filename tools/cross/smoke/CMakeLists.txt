cmake_minimum_required(VERSION 3.21)
project(sn-cross-smoke LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

find_package(Qt6 REQUIRED COMPONENTS Widgets GuiPrivate)  # GuiPrivate: QRhi headers
find_package(Qt6 QUIET COMPONENTS CanvasPainter)

add_executable(sn-cross-smoke main.cpp)
target_link_libraries(sn-cross-smoke PRIVATE Qt6::Widgets Qt6::GuiPrivate)

if(TARGET Qt6::CanvasPainter)
    target_link_libraries(sn-cross-smoke PRIVATE Qt6::CanvasPainter)
    target_compile_definitions(sn-cross-smoke PRIVATE SN_HAVE_CANVAS_PAINTER)
    message(STATUS "Canvas Painter: found (${Qt6CanvasPainter_VERSION})")
else()
    message(STATUS "Canvas Painter: not found")
endif()
