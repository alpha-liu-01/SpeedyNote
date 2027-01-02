# The program that reads thoroughly, with the large model (LargeModel.h). SpeedyNote works the same without it.
# It can also be built by itself: cmake -S source/thorough -B build-thorough
if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    cmake_minimum_required(VERSION 3.16)
    project(speedynote-thorough C CXX)
    if(NOT CMAKE_BUILD_TYPE)
        set(CMAKE_BUILD_TYPE Release)
    endif()
endif()
# Nothing of what the app is compiled with: ggml needs exact arithmetic, and chooses what the processor can by itself
set_property(DIRECTORY PROPERTY COMPILE_DEFINITIONS "")
set_property(DIRECTORY PROPERTY INCLUDE_DIRECTORIES "")
if(MSVC)
    set_property(DIRECTORY PROPERTY COMPILE_OPTIONS "")
else()
    set_property(DIRECTORY PROPERTY COMPILE_OPTIONS "-O3;-DNDEBUG")
endif()
add_subdirectory(../../thirdparty/llama ${CMAKE_CURRENT_BINARY_DIR}/llama EXCLUDE_FROM_ALL)

add_executable(speedynote-thorough Main.cpp LargeModel.cpp LargeModel.h)
set_target_properties(speedynote-thorough PROPERTIES CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON AUTOMOC OFF AUTORCC OFF AUTOUIC OFF
    BUILD_RPATH_USE_ORIGIN ON INSTALL_RPATH "$ORIGIN" RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/thorough)
if(ANDROID)
    set_target_properties(speedynote-thorough PROPERTIES PREFIX "lib" SUFFIX ".so")
    target_link_options(speedynote-thorough PRIVATE "-Wl,-rpath,$ORIGIN")
    foreach(_part speedynote-thorough ${SPEEDYNOTE_LLAMA_PARTS})
        target_link_options(${_part} PRIVATE "-Wl,-z,max-page-size=16384")  # newer devices need it, as Qt does for the app
    endforeach()
endif()
if(MINGW)
    # In a folder of its own, without the C++ library that is beside the app
    foreach(_part speedynote-thorough ${SPEEDYNOTE_LLAMA_PARTS})
        target_link_options(${_part} PRIVATE -static)
    endforeach()
endif()
find_package(Threads REQUIRED)
target_link_libraries(speedynote-thorough PRIVATE sn-llama sn-mtmd Threads::Threads)
if(SPEEDYNOTE_LLAMA_PARTS)
    set_target_properties(${SPEEDYNOTE_LLAMA_PARTS} PROPERTIES
        LIBRARY_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/thorough RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/thorough
        INSTALL_RPATH "$ORIGIN" BUILD_RPATH_USE_ORIGIN ON)
endif()
if(NOT CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    set(SPEEDYNOTE_LLAMA_PARTS "${SPEEDYNOTE_LLAMA_PARTS}" PARENT_SCOPE)
endif()
