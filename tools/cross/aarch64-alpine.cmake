# CMake toolchain: clang cross-compiling for aarch64 Alpine (musl), R3.1.
# Used inside the speedynote-cross-aarch64 image (Dockerfile.alpine-edge-cross).

set(CMAKE_SYSTEM_NAME Linux)
set(CMAKE_SYSTEM_PROCESSOR aarch64)

set(SN_TRIPLE aarch64-alpine-linux-musl)
if(NOT SN_SYSROOT)
    set(SN_SYSROOT /sysroot)
endif()

set(CMAKE_SYSROOT ${SN_SYSROOT})
set(CMAKE_C_COMPILER clang)
set(CMAKE_CXX_COMPILER clang++)
set(CMAKE_C_COMPILER_TARGET ${SN_TRIPLE})
set(CMAKE_CXX_COMPILER_TARGET ${SN_TRIPLE})
set(CMAKE_ASM_COMPILER_TARGET ${SN_TRIPLE})
set(CMAKE_LINKER_TYPE LLD)

# Search the sysroot for libraries, headers and packages; programs come from
# the host (moc, rcc and friends are found through QT_HOST_PATH).
set(CMAKE_FIND_ROOT_PATH ${SN_SYSROOT})
set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_PACKAGE ONLY)

# Qt: target packages from the sysroot, host tools from the image's own Qt.
set(QT_HOST_PATH /usr CACHE PATH "")
set(QT_HOST_PATH_CMAKE_DIR /usr/lib/cmake CACHE PATH "")

set(ENV{PKG_CONFIG_SYSROOT_DIR} ${SN_SYSROOT})
set(ENV{PKG_CONFIG_LIBDIR} "${SN_SYSROOT}/usr/lib/pkgconfig:${SN_SYSROOT}/usr/share/pkgconfig")
set(ENV{PKG_CONFIG_PATH} "")
