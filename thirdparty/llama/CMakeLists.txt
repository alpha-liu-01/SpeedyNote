# llama.cpp, as SpeedyNote uses it: ggml, llama and mtmd (pictures), for one small program (source/thorough).
# Everything else in this folder is unchanged, but for what README.md says.
# SPEEDYNOTE_LLAMA_SOURCE=<folder>: another, whole copy of llama.cpp, for example with CUDA
set(SPEEDYNOTE_LLAMA_SOURCE "" CACHE PATH "A whole copy of llama.cpp instead of the part in thirdparty/llama (for CUDA, ROCm)")
if(SPEEDYNOTE_LLAMA_SOURCE)
    set(_llama ${SPEEDYNOTE_LLAMA_SOURCE})
    set(_mtmd ${SPEEDYNOTE_LLAMA_SOURCE}/tools/mtmd)
else()
    set(_llama ${CMAKE_CURRENT_SOURCE_DIR})
    set(_mtmd ${CMAKE_CURRENT_SOURCE_DIR}/mtmd)
endif()

set(CMAKE_AUTOMOC OFF)
set(CMAKE_AUTORCC OFF)
set(CMAKE_AUTOUIC OFF)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)
find_package(Threads REQUIRED)

# ----- ggml. What calculates is loaded when the program starts, and it takes what the processor can. So it also starts
# where there is no Vulkan. Apple's processors are all alike: there, everything is in the program
if(APPLE OR CMAKE_SIZEOF_VOID_P EQUAL 4)
    set(SPEEDYNOTE_LLAMA_IN_PARTS OFF)
else()
    set(SPEEDYNOTE_LLAMA_IN_PARTS ON)
endif()
set(BUILD_SHARED_LIBS ${SPEEDYNOTE_LLAMA_IN_PARTS})
set(GGML_BACKEND_DL ${SPEEDYNOTE_LLAMA_IN_PARTS})
set(GGML_CPU_ALL_VARIANTS ${SPEEDYNOTE_LLAMA_IN_PARTS})
set(GGML_NATIVE OFF)
unset(GGML_AVAILABLE_BACKENDS CACHE)   # ggml only adds to it: what an option has switched off since would stay
set(GGML_OPENMP OFF)   # its own threads: one library less in the packages
set(GGML_CCACHE OFF)
set(GGML_BUILD_TESTS OFF)
set(GGML_BUILD_EXAMPLES OFF)
set(GGML_ALL_WARNINGS OFF)
set(GGML_BLAS OFF)
if(CMAKE_SIZEOF_VOID_P EQUAL 4)
    set(GGML_LLAMAFILE OFF)
endif()
if(NOT SPEEDYNOTE_LLAMA_IN_PARTS)
    if(CMAKE_SYSTEM_PROCESSOR MATCHES "^(x86_64|AMD64|amd64)$")
        foreach(_feature SSE42 AVX AVX2 BMI2 FMA F16C)  # Macs since 2013
            set(GGML_${_feature} ON)
        endforeach()
    endif()
endif()
if(EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/VERSION)
    file(STRINGS ${CMAKE_CURRENT_SOURCE_DIR}/VERSION LLAMA_VERSION LIMIT_COUNT 1)
endif()
if(APPLE)
    enable_language(OBJC)   # the app has Objective-C++, and CMake would take the files for Metal for that
endif()
add_subdirectory(${_llama}/ggml ggml EXCLUDE_FROM_ALL)
if(TARGET ggml-vulkan)
    # The headers of SPIR-V come with shaderc: one package less to install
    if(GGML_VULKAN_SHADERC_SOURCE_DIR)
        target_include_directories(ggml-vulkan PRIVATE ${GGML_VULKAN_SHADERC_SOURCE_DIR}/third_party/spirv-headers/include)
    else()
        target_include_directories(ggml-vulkan PRIVATE ${CMAKE_BINARY_DIR}/vk-shaderc/_deps/spirv-headers-src/include)
    endif()
endif()
if(APPLE AND TARGET ggml-metal)
    file(GLOB _metal ${_llama}/ggml/src/ggml-metal/*.m)
    set_source_files_properties(${_metal} TARGET_DIRECTORY ggml-metal PROPERTIES LANGUAGE OBJC)
endif()

# ----- llama
set(BUILD_SHARED_LIBS OFF)
file(GLOB _core ${_llama}/src/*.cpp)
file(GLOB _models ${_llama}/src/models/*.cpp)
if(NOT SPEEDYNOTE_LLAMA_SOURCE)   # a whole copy has the real ones
    list(APPEND _models ${CMAKE_CURRENT_SOURCE_DIR}/left-out-text.cpp)
endif()
add_library(sn-llama STATIC EXCLUDE_FROM_ALL ${_core} ${_models})
configure_file(${_llama}/src/llama-version.h.in ${CMAKE_CURRENT_BINARY_DIR}/llama-version.h @ONLY)
target_include_directories(sn-llama PRIVATE ${_llama}/src ${CMAKE_CURRENT_BINARY_DIR} PUBLIC ${_llama}/include)
target_link_libraries(sn-llama PUBLIC ggml PRIVATE Threads::Threads)

# ----- mtmd, without reading files of pictures, sound and video
file(GLOB _pictures ${_mtmd}/mtmd*.cpp)
list(FILTER _pictures EXCLUDE REGEX "mtmd-(cli|helper)")
file(GLOB _encoders ${_mtmd}/models/*.cpp)
if(NOT SPEEDYNOTE_LLAMA_SOURCE)
    list(APPEND _encoders ${CMAKE_CURRENT_SOURCE_DIR}/left-out-pictures.cpp)
endif()
add_library(sn-mtmd STATIC EXCLUDE_FROM_ALL ${_pictures} ${_encoders})
target_include_directories(sn-mtmd PUBLIC ${_mtmd})
target_compile_definitions(sn-mtmd PRIVATE _USE_MATH_DEFINES)
target_link_libraries(sn-mtmd PUBLIC ggml sn-llama PRIVATE Threads::Threads)

set_source_files_properties(${_core} ${_pictures} PROPERTIES SKIP_UNITY_BUILD_INCLUSION ON)
set_target_properties(sn-llama sn-mtmd PROPERTIES UNITY_BUILD ON UNITY_BUILD_BATCH_SIZE 16 CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON)
if(NOT MSVC)
    target_compile_options(sn-llama PRIVATE -w)
    target_compile_options(sn-mtmd PRIVATE -w)
endif()

# What has to be beside the program
set(_parts "")
if(SPEEDYNOTE_LLAMA_IN_PARTS)
    set(_parts ggml ggml-base ${GGML_AVAILABLE_BACKENDS})
    # For the processors of these, others among them do nearly as well
    list(FILTER _parts EXCLUDE REGEX "ggml-cpu-(ivybridge|piledriver|cannonlake|cascadelake|cooperlake|sapphirerapids|armv8.2_3|android_armv8.2_1|android_armv9.2_1)$")
    if(NOT WIN32)
        list(FILTER _parts EXCLUDE REGEX "ggml-cpu-armv8.2_1$")
    endif()
endif()
set(SPEEDYNOTE_LLAMA_PARTS "${_parts}" PARENT_SCOPE)
