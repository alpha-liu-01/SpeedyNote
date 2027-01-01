# Only ncnn, with the options of thirdparty/ncnn: for take_ncnn.sh, to see which files a build uses.
cmake_minimum_required(VERSION 3.16)
project(reader_ncnn C CXX)
set(CMAKE_CXX_STANDARD 17)
include(${NCNN_DIR}/options.cmake)
add_subdirectory(${NCNN_DIR} ncnn)
