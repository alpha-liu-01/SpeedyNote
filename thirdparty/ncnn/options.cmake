# What SpeedyNote needs of ncnn, and nothing else: reading lines of handwriting on the processor, with one thread and
# 32 bit floating point. So every ARM device runs the same code, and gives the same text.
foreach(_off OPENMP VULKAN SIMPLEVK C_API PLATFORM_API BENCHMARK BATCH PIXEL PIXEL_ROTATE PIXEL_AFFINE PIXEL_DRAWING INSTALL_SDK
        INT8 BF16 WEIGHT_QUANT BUILD_BENCHMARK BUILD_TOOLS BUILD_EXAMPLES BUILD_TESTS PYTHON DISABLE_RTTI DISABLE_EXCEPTION STDIO
        AVX2 AVX512 AVX512VNNI AVX512BF16 AVX512FP16 AVXVNNI AVXVNNIINT8 AVXVNNIINT16 AVXNECONVERT XOP F16C FMA4
        ARM82 ARM82DOT ARM82FP16FML ARM84BF16 ARM84I8MM ARM86SVE)
    set(NCNN_${_off} OFF)  # CMP0077 is NEW
endforeach()
if(NOT CMAKE_SYSTEM_PROCESSOR MATCHES "^(x86|AMD64|amd64|i.86)")
    set(NCNN_RUNTIME_CPU OFF)
endif()
set(_layers BinaryOp Concat Convolution ConvolutionDepthWise GELU Gemm HardSigmoid Input LayerNorm MultiHeadAttention Padding
    Permute Pooling Reduction Reshape Sigmoid Softmax Split Squeeze Swish
    Packing Flatten InnerProduct ReLU Clip HardSwish Mish Cast Crop)  # those that others make for themselves
file(STRINGS ${CMAKE_CURRENT_LIST_DIR}/src/CMakeLists.txt _all REGEX "^ncnn_add_layer\\(")
foreach(_layer IN LISTS _all)
    string(REGEX REPLACE "^ncnn_add_layer\\(([A-Za-z0-9_]+).*" "\\1" _layer "${_layer}")
    string(TOLOWER "${_layer}" _name)
    if(_layer IN_LIST _layers)
        set(WITH_LAYER_${_name} ON)
    else()
        set(WITH_LAYER_${_name} OFF)
    endif()
endforeach()
