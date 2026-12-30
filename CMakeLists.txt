cmake_minimum_required(VERSION 3.16)
cmake_policy(SET CMP0074 NEW)

project(SpeedyNote VERSION 2.0.0 LANGUAGES C CXX)
# "alpha1", "beta2" or "rc1" before a release, "" for the release itself. The packaging
# scripts and workflows get both from tools/version.sh.
set(SPEEDYNOTE_PRERELEASE "alpha2")
set(SPEEDYNOTE_VERSION "${PROJECT_VERSION}")
if(SPEEDYNOTE_PRERELEASE)
    string(APPEND SPEEDYNOTE_VERSION "-${SPEEDYNOTE_PRERELEASE}")
endif()
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# ============================================================================
# Build Options
# ============================================================================
option(ENABLE_DEBUG_OUTPUT "Enable verbose debug output (qDebug prints)" OFF)
option(ENABLE_SANITIZERS "Enable AddressSanitizer + LeakSanitizer for memory debugging" OFF)
option(ENABLE_BENCHMARK "Build the scripted canvas benchmark (--bench-pdf); Qt 6 desktop only" OFF)
option(ENABLE_INPUT_RECORDER "Record touch and pen gestures (--record-input; on Android and iOS the app is only that)" OFF)
# Windows Ink OCR defaults to ON for 64-bit Qt6 Windows builds and can be turned
# off with -DSPEEDYNOTE_ENABLE_WINDOWS_INK_OCR=OFF (e.g. on toolchains where
# cppwinrt does not build). USE_QT5 is declared further down, but a -DUSE_QT5=ON
# given on the command line is already in the cache at this point.
if(WIN32 AND NOT USE_QT5 AND CMAKE_SIZEOF_VOID_P EQUAL 8)
    set(_SPEEDYNOTE_WINDOWS_INK_OCR_DEFAULT ON)
else()
    set(_SPEEDYNOTE_WINDOWS_INK_OCR_DEFAULT OFF)
endif()
option(SPEEDYNOTE_ENABLE_WINDOWS_INK_OCR "Enable Windows Ink handwriting recognition (requires Windows 10 1703+, 64-bit Qt6)" ${_SPEEDYNOTE_WINDOWS_INK_OCR_DEFAULT})
option(SPEEDYNOTE_ENABLE_MLKIT_INK_OCR "Enable ML Kit Digital Ink OCR (Android/iOS)" OFF)
option(SPEEDYNOTE_ENABLE_VISION_OCR "Enable Apple Vision OCR (macOS)" OFF)
option(SPEEDYNOTE_ENABLE_PADDLE_OCR "Enable PaddleOCR raster OCR (Linux, via vendored ONNX Runtime)" OFF)

if(ENABLE_DEBUG_OUTPUT)
    add_compile_definitions(SPEEDYNOTE_DEBUG)
    # Absolute source dir so debug-only golden-image tests can locate baselines
    # under tests/ocr/golden/ at runtime (see source/ocr/OcrGoldenTests.h).
    add_compile_definitions(SPEEDYNOTE_SOURCE_DIR="${CMAKE_SOURCE_DIR}")
    message(STATUS "Debug output: ENABLED")
else()
    message(STATUS "Debug output: DISABLED")
endif()

if(ENABLE_SANITIZERS)
    add_compile_options(-fsanitize=address -fno-omit-frame-pointer -g)
    add_link_options(-fsanitize=address)
    message(STATUS "Sanitizers: AddressSanitizer ENABLED")
endif()

# ============================================================================
# Qt Version Selection
# ============================================================================
option(USE_QT5 "Build with Qt5 instead of Qt6 (for 32-bit Windows)" OFF)
if(USE_QT5)
    set(QT_VERSION_MAJOR 5)
    message(STATUS "Qt version: Qt5")
else()
    set(QT_VERSION_MAJOR 6)
    message(STATUS "Qt version: Qt6")
endif()

# ============================================================================
# Qt Automatic Features (must be set before finding Qt)
# ============================================================================
set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTORCC ON)
set(CMAKE_AUTOUIC ON)

# ============================================================================
# Platform Detection and Configuration
# ============================================================================

# iOS detection: Qt's iOS toolchain sets CMAKE_SYSTEM_NAME to "iOS".
# Define IOS early so it can be tested before APPLE (which is true for both macOS and iOS).
if(CMAKE_SYSTEM_NAME STREQUAL "iOS")
    set(IOS TRUE)
endif()

# HarmonyOS: the OHOS toolchain sets CMAKE_SYSTEM_NAME to "OHOS" and defines
# OHOS itself, so no detection is needed here. What does need care is that CMake
# considers OHOS a UNIX (UNIX is 1, LINUX is empty), so every "UNIX means Linux
# desktop" test in this file needs an explicit "AND NOT OHOS", and every OHOS
# branch below must come *before* the corresponding UNIX one.

# Auto-enable ML Kit Digital Ink OCR on Android/iOS
if(ANDROID OR IOS)
    set(SPEEDYNOTE_ENABLE_MLKIT_INK_OCR ON CACHE BOOL "" FORCE)
    message(STATUS "ML Kit Digital Ink OCR: ENABLED (${CMAKE_SYSTEM_NAME})")
endif()

# Auto-enable Apple Vision OCR on macOS desktop (APPLE is true for iOS too,
# so the explicit "AND NOT IOS" guard is required).
if(APPLE AND NOT IOS)
    set(SPEEDYNOTE_ENABLE_VISION_OCR ON CACHE BOOL "" FORCE)
    message(STATUS "Apple Vision OCR: ENABLED")
endif()

# The Vision bridge and the macOS dark-mode helper are Objective-C++ (.mm).
# macOS desktop builds otherwise use only C/C++, so OBJCXX must be enabled
# explicitly (the iOS branch does the same for the ML Kit bridge). The macOS
# clause is separate from the Vision one so the platform helper still builds if
# Vision OCR is ever turned off.
if(SPEEDYNOTE_ENABLE_VISION_OCR OR (APPLE AND NOT IOS))
    enable_language(OBJCXX)
endif()

# Auto-enable PaddleOCR raster OCR on Linux desktop, but only when the vendored
# ONNX Runtime AND the mandatory default recognition model are both present
# (mirrors the iOS ML Kit auto-disable pattern: graceful, no hard failure).
# Populate them with linux/fetch-onnxruntime.sh + linux/fetch-ocr-models.sh.
if(UNIX AND NOT APPLE AND NOT ANDROID AND NOT OHOS)
    set(ONNXRUNTIME_ROOT "${CMAKE_SOURCE_DIR}/linux/onnxruntime-build")
    file(GLOB _ort_libs "${ONNXRUNTIME_ROOT}/lib/libonnxruntime.so*")

    # The vendored runtime is a prebuilt glibc binary for one CPU arch. Skip it
    # on musl (Alpine, postmarketOS) and when it was fetched for another arch
    # (cross builds see the host's copy), instead of failing at link time.
    include(CheckCXXSourceCompiles)
    check_cxx_source_compiles("#include <features.h>
        #ifndef __GLIBC__
        #error not glibc
        #endif
        int main() { return 0; }" SPEEDYNOTE_HAVE_GLIBC)
    set(_ort_arch_ok FALSE)
    if(_ort_libs)
        list(GET _ort_libs 0 _ort_lib)
        get_filename_component(_ort_lib "${_ort_lib}" REALPATH)
        file(READ "${_ort_lib}" _ort_machine OFFSET 18 LIMIT 2 HEX)  # ELF e_machine
        if((_ort_machine STREQUAL "3e00" AND CMAKE_SYSTEM_PROCESSOR MATCHES "^(x86_64|AMD64|amd64)$")
           OR (_ort_machine STREQUAL "b700" AND CMAKE_SYSTEM_PROCESSOR MATCHES "^(aarch64|arm64|ARM64)$"))
            set(_ort_arch_ok TRUE)
        endif()
    endif()

    if(_ort_libs AND (NOT SPEEDYNOTE_HAVE_GLIBC OR NOT _ort_arch_ok))
        set(SPEEDYNOTE_ENABLE_PADDLE_OCR OFF CACHE BOOL "" FORCE)
        if(NOT SPEEDYNOTE_HAVE_GLIBC)
            set(_ort_why "not a glibc target")
        else()
            set(_ort_why "fetched for another CPU arch than ${CMAKE_SYSTEM_PROCESSOR}")
        endif()
        message(STATUS "PaddleOCR raster OCR: DISABLED (the vendored ONNX Runtime "
                       "does not match this target: ${_ort_why})")
    elseif(_ort_libs
       AND EXISTS "${ONNXRUNTIME_ROOT}/include/onnxruntime_cxx_api.h"
       AND EXISTS "${CMAKE_SOURCE_DIR}/linux/ocr-models/latin_rec.onnx")
        set(SPEEDYNOTE_ENABLE_PADDLE_OCR ON CACHE BOOL "" FORCE)
        message(STATUS "PaddleOCR raster OCR: ENABLED (ONNX Runtime + models found)")
    else()
        set(SPEEDYNOTE_ENABLE_PADDLE_OCR OFF CACHE BOOL "" FORCE)
        message(WARNING "PaddleOCR raster OCR: DISABLED -- vendored ONNX Runtime or "
                        "default model not found under linux/. OCR will be unavailable "
                        "on Linux. Run linux/fetch-onnxruntime.sh and "
                        "linux/fetch-ocr-models.sh, then reconfigure.")
    endif()
endif()

if(WIN32)
    # =========================================================================
    # Windows Configuration
    # =========================================================================
    message(STATUS "🪟 Configuring for Windows")
    
    # Detect architecture and set toolchain paths
    # Only set defaults if not already provided via -DQT_PATH=...
    if(CMAKE_SYSTEM_PROCESSOR MATCHES "arm64|ARM64|aarch64|AARCH64")
        if(NOT DEFINED QT_PATH OR QT_PATH STREQUAL "")
            set(QT_PATH "C:/msys64/clangarm64" CACHE PATH "Path to Qt installation")
        endif()
        set(MSYS2_PACKAGE_PREFIX "mingw-w64-clang-aarch64")
        message(STATUS "Detected ARM64 Windows - using clangarm64 toolchain")
    elseif(CMAKE_SIZEOF_VOID_P EQUAL 4)
        if(NOT DEFINED QT_PATH OR QT_PATH STREQUAL "")
            set(QT_PATH "C:/Qt/5.15.2/mingw81_32" CACHE PATH "Path to Qt installation")
        endif()
        set(MSYS2_PACKAGE_PREFIX "mingw-w64-i686")
        message(STATUS "Detected x86 (32-bit) Windows - using standalone Qt5 SDK")
    else()
        if(NOT DEFINED QT_PATH OR QT_PATH STREQUAL "")
            set(QT_PATH "C:/msys64/clang64" CACHE PATH "Path to Qt installation")
        endif()
        set(MSYS2_PACKAGE_PREFIX "mingw-w64-clang-x86_64")
        message(STATUS "Detected x86_64 Windows - using clang64 toolchain")
    endif()
    
    # Convert paths to forward slashes to avoid escaping issues with backslashes
    file(TO_CMAKE_PATH "${QT_PATH}" QT_PATH)
    message(STATUS "QT_PATH: ${QT_PATH}")

    # CMake paths
    set(CMAKE_PREFIX_PATH "${QT_PATH}/lib/cmake")
    include_directories(${CMAKE_CURRENT_BINARY_DIR})

    # Find dependencies
    if(ENABLE_DEBUG_OUTPUT)
        find_package(Qt${QT_VERSION_MAJOR} REQUIRED COMPONENTS Core Gui Widgets Concurrent Xml Network Svg Test)
    else()
        find_package(Qt${QT_VERSION_MAJOR} REQUIRED COMPONENTS Core Gui Widgets Concurrent Xml Network Svg)
    endif()
    if(USE_QT5)
        find_package(PkgConfig QUIET)
    else()
        find_package(PkgConfig REQUIRED)
    endif()
    # Poppler removed - using MuPDF exclusively for PDF rendering

    # Windows Ink OCR: the default (ON for 64-bit Qt6) is set with the option at
    # the top of this file; -DSPEEDYNOTE_ENABLE_WINDOWS_INK_OCR=ON/OFF overrides it.
    if(SPEEDYNOTE_ENABLE_WINDOWS_INK_OCR)
        message(STATUS "Windows Ink OCR: ENABLED")
    else()
        message(STATUS "Windows Ink OCR: DISABLED")
    endif()

    # MuPDF for PDF export
    if(CMAKE_SIZEOF_VOID_P EQUAL 4)
        # -----------------------------------------------------------------
        # 32-bit Windows: cross-compiled MuPDF from win32/mupdf-build/
        # Built by private_scripts/build-mupdf-win32.sh (all deps bundled)
        # -----------------------------------------------------------------
        set(MUPDF_WIN32_DIR "${CMAKE_SOURCE_DIR}/win32/mupdf-build")
        if(NOT MUPDF_INCLUDE_DIR)
            set(MUPDF_INCLUDE_DIR "${MUPDF_WIN32_DIR}/include")
        endif()
        if(EXISTS "${MUPDF_WIN32_DIR}/lib/libmupdf.a")
            message(STATUS "✅ MuPDF found for PDF export (static, win32)")
            add_compile_definitions(SPEEDYNOTE_MUPDF_EXPORT)
            set(MUPDF_FOUND TRUE)
            set(MUPDF_LIBRARIES
                "${MUPDF_WIN32_DIR}/lib/libmupdf.a"
                "${MUPDF_WIN32_DIR}/lib/libmupdf-third.a")
        else()
            message(STATUS "⚠️ MuPDF not found - PDF export will be disabled")
            message(STATUS "   Build with: ./private_scripts/build-mupdf-win32.sh (in MSYS2)")
            set(MUPDF_FOUND FALSE)
        endif()
    else()
        # -----------------------------------------------------------------
        # 64-bit Windows: MuPDF via MSYS2 packages
        # Try dynamic linking first (libmupdf.dll.a), fallback to static
        # -----------------------------------------------------------------
        set(MUPDF_INCLUDE_DIR "${QT_PATH}/include")

        if(EXISTS "${QT_PATH}/lib/libmupdf.dll.a")
            set(MUPDF_LIBRARY "${QT_PATH}/lib/libmupdf.dll.a")
            message(STATUS "✅ MuPDF found for PDF export (dynamic): ${MUPDF_LIBRARY}")
            add_compile_definitions(SPEEDYNOTE_MUPDF_EXPORT)
            set(MUPDF_FOUND TRUE)
            set(MUPDF_LIBRARIES ${MUPDF_LIBRARY})

            if(EXISTS "${QT_PATH}/lib/libmujs.dll.a")
                list(APPEND MUPDF_LIBRARIES "${QT_PATH}/lib/libmujs.dll.a")
                message(STATUS "   Found mujs (dynamic)")
            endif()
            message(STATUS "   Note: Requires libmupdf.dll at runtime (copied by ntldd)")

        elseif(EXISTS "${QT_PATH}/lib/libmupdf.a")
            set(MUPDF_LIBRARY "${QT_PATH}/lib/libmupdf.a")
            message(STATUS "✅ MuPDF found for PDF export (static): ${MUPDF_LIBRARY}")
            add_compile_definitions(SPEEDYNOTE_MUPDF_EXPORT)
            set(MUPDF_FOUND TRUE)
            set(MUPDF_LIBRARIES ${MUPDF_LIBRARY})

            if(EXISTS "${QT_PATH}/lib/libmupdf-third.a")
                list(APPEND MUPDF_LIBRARIES "${QT_PATH}/lib/libmupdf-third.a")
                message(STATUS "   Found mupdf-third")
            endif()

            if(EXISTS "${QT_PATH}/lib/libmujs.a")
                list(APPEND MUPDF_LIBRARIES "${QT_PATH}/lib/libmujs.a")
                message(STATUS "   Found mujs (static)")
            elseif(EXISTS "${QT_PATH}/lib/libmujs.dll.a")
                list(APPEND MUPDF_LIBRARIES "${QT_PATH}/lib/libmujs.dll.a")
                message(STATUS "   Found mujs (dynamic)")
            endif()

            # Static MuPDF needs these dependencies via pkg-config
            pkg_check_modules(HARFBUZZ REQUIRED IMPORTED_TARGET harfbuzz)
            pkg_check_modules(FREETYPE REQUIRED IMPORTED_TARGET freetype2)
            pkg_check_modules(LIBJPEG REQUIRED IMPORTED_TARGET libjpeg)
            pkg_check_modules(LIBOPENJP2 REQUIRED IMPORTED_TARGET libopenjp2)
            pkg_check_modules(ZLIB REQUIRED IMPORTED_TARGET zlib)
            pkg_check_modules(JBIG2DEC QUIET IMPORTED_TARGET jbig2dec)
            pkg_check_modules(GUMBO QUIET IMPORTED_TARGET gumbo)
            pkg_check_modules(BROTLIDEC QUIET IMPORTED_TARGET libbrotlidec)
            pkg_check_modules(BROTLIENC QUIET IMPORTED_TARGET libbrotlienc)

            list(APPEND MUPDF_LIBRARIES
                PkgConfig::HARFBUZZ PkgConfig::FREETYPE PkgConfig::LIBJPEG
                PkgConfig::LIBOPENJP2 PkgConfig::ZLIB)
            if(JBIG2DEC_FOUND)
                list(APPEND MUPDF_LIBRARIES PkgConfig::JBIG2DEC)
            endif()
            if(GUMBO_FOUND)
                list(APPEND MUPDF_LIBRARIES PkgConfig::GUMBO)
            endif()
            if(BROTLIDEC_FOUND)
                list(APPEND MUPDF_LIBRARIES PkgConfig::BROTLIDEC)
            endif()
            if(BROTLIENC_FOUND)
                list(APPEND MUPDF_LIBRARIES PkgConfig::BROTLIENC)
            endif()
            message(STATUS "   Note: Statically linked (no libmupdf.dll needed)")
        else()
            message(STATUS "⚠️ MuPDF not found - PDF export will be disabled")
            message(STATUS "   Checked: ${QT_PATH}/lib/libmupdf.dll.a (dynamic)")
            message(STATUS "   Checked: ${QT_PATH}/lib/libmupdf.a (static)")
            message(STATUS "   Install with: pacman -S ${MSYS2_PACKAGE_PREFIX}-mupdf")
            set(MUPDF_FOUND FALSE)
        endif()
    endif()
    
    message(STATUS "   MuPDF libraries: ${MUPDF_LIBRARIES}")

    # Add MuPDF include directory if found
    if(MUPDF_FOUND)
        include_directories(${MUPDF_INCLUDE_DIR})
    endif()

    # CPU optimizations
    if(CMAKE_SYSTEM_PROCESSOR MATCHES "arm64|ARM64|aarch64|AARCH64")
        message(STATUS "🚀 Optimizing for ARM64 Windows (Snapdragon)")
        add_compile_options(-mcpu=cortex-a75 -march=armv8.2-a+fp16+rcpc+dotprod
            -O3 -ffast-math -ftree-vectorize -fvectorize -flto=thin
            -fomit-frame-pointer -funroll-loops -DNDEBUG)
        set(CMAKE_EXE_LINKER_FLAGS "${CMAKE_EXE_LINKER_FLAGS} -flto=thin")
    elseif(CMAKE_SIZEOF_VOID_P EQUAL 4)
        message(STATUS "🚀 Optimizing for x86 (32-bit) Windows (Core Duo / Atom+)")
        add_compile_options(-march=prescott -mtune=generic -mfpmath=sse
            -O3 -ffast-math -DNDEBUG)
    else()
        message(STATUS "🚀 Optimizing for x86_64 Windows (Nehalem+)")
        add_compile_options(-march=nehalem -msse4.2 -O3 -ffast-math -DNDEBUG)
    endif()

    # Windows resources (version substituted from project(VERSION ...))
    enable_language(RC)
    configure_file(app_icon.rc.in "${CMAKE_CURRENT_BINARY_DIR}/app_icon.rc" @ONLY)
    set(WIN_RESOURCES "${CMAKE_CURRENT_BINARY_DIR}/app_icon.rc")

    # Architecture suffix used in the installer filename and as a key for the
    # Inno Setup #if MyArch == "arm64" gate (see packaging.iss.in).
    if(CMAKE_SYSTEM_PROCESSOR MATCHES "arm64|ARM64|aarch64|AARCH64")
        set(WIN_INSTALLER_ARCH "arm64")
    elseif(CMAKE_SIZEOF_VOID_P EQUAL 4)
        set(WIN_INSTALLER_ARCH "x86")
    else()
        set(WIN_INSTALLER_ARCH "amd64")
    endif()

    # Inno Setup script (version substituted from project(VERSION ...))
    configure_file(packaging.iss.in "${CMAKE_SOURCE_DIR}/packaging.iss" @ONLY)

elseif(IOS)
    # =========================================================================
    # iPadOS Configuration
    # =========================================================================
    message(STATUS "📱 Configuring for iPadOS")
    
    set(CMAKE_OSX_DEPLOYMENT_TARGET "16.0" CACHE STRING "Minimum iPadOS version")
    
    find_package(Qt${QT_VERSION_MAJOR} REQUIRED COMPONENTS Core Gui Widgets Concurrent Xml Network Svg)
    
    # MuPDF paths (cross-compiled separately via ios/build-mupdf.sh)
    # Libraries and headers are under ios/mupdf-build/.
    if(NOT MUPDF_INCLUDE_DIR)
        set(MUPDF_INCLUDE_DIR "${CMAKE_SOURCE_DIR}/ios/mupdf-build/include")
    endif()
    if(NOT MUPDF_LIBRARIES)
        set(MUPDF_LIBRARIES
            "${CMAKE_SOURCE_DIR}/ios/mupdf-build/lib/libmupdf.a"
            "${CMAKE_SOURCE_DIR}/ios/mupdf-build/lib/libmupdf-third.a")
    endif()
    
    include_directories(${CMAKE_CURRENT_BINARY_DIR} ${MUPDF_INCLUDE_DIR})
    
    # MuPDF is always available on iOS (cross-compiled in Phase 2)
    add_compile_definitions(SPEEDYNOTE_MUPDF_EXPORT)
    message(STATUS "✅ MuPDF PDF export enabled for iPadOS")
    
    set(WIN_RESOURCES "")

elseif(APPLE)
    # =========================================================================
    # macOS Configuration
    # =========================================================================
    message(STATUS "🍎 Configuring for macOS")
    
    # macOS 12 is the floor: it is Qt 6.9's documented minimum target, and it
    # is only reachable because the MuPDF static build below replaces the
    # Homebrew dylibs that used to pin the app to macOS 14.
    set(CMAKE_OSX_DEPLOYMENT_TARGET "12.0" CACHE STRING "Minimum macOS version")
    
    # Homebrew paths
    if(CMAKE_SYSTEM_PROCESSOR MATCHES "arm64|aarch64")
        set(HOMEBREW_PREFIX "/opt/homebrew")
        message(STATUS "Detected Apple Silicon - using ${HOMEBREW_PREFIX}")
    else()
        set(HOMEBREW_PREFIX "/usr/local")
        message(STATUS "Detected Intel Mac - using ${HOMEBREW_PREFIX}")
    endif()
    
    # Only point at Homebrew's Qt when no Qt was supplied externally. CI
    # installs a version-pinned Qt via aqtinstall and passes it in through
    # CMAKE_PREFIX_PATH / QT_ROOT_DIR; overwriting that here would silently
    # drag in whatever Homebrew happens to have. A bare local `cmake ..` still
    # lands on the Homebrew Qt exactly as before.
    # ENV{CMAKE_PREFIX_PATH} matters as much as the CMake variable: CMake reads
    # the environment one during find_package, but it does not populate the
    # variable from it, so a naive `if(NOT CMAKE_PREFIX_PATH)` would look empty
    # and then overwrite it with Homebrew's path -- which does take precedence.
    # install-qt-action sets both QT_ROOT_DIR and CMAKE_PREFIX_PATH this way.
    if(NOT CMAKE_PREFIX_PATH
       AND NOT QT_ROOT_DIR
       AND NOT DEFINED ENV{QT_ROOT_DIR}
       AND NOT DEFINED ENV{CMAKE_PREFIX_PATH})
        if(USE_QT5)
            set(CMAKE_PREFIX_PATH "${HOMEBREW_PREFIX}/opt/qt@5")
        else()
            set(CMAKE_PREFIX_PATH "${HOMEBREW_PREFIX}/opt/qt@6")
        endif()
        message(STATUS "Qt prefix: ${CMAKE_PREFIX_PATH} (Homebrew default)")
    else()
        message(STATUS "Qt prefix: supplied externally (CMAKE_PREFIX_PATH / QT_ROOT_DIR)")
    endif()
    include_directories(${CMAKE_CURRENT_BINARY_DIR})
    
    # Find dependencies
    if(ENABLE_DEBUG_OUTPUT)
        find_package(Qt${QT_VERSION_MAJOR} REQUIRED COMPONENTS Core Gui Widgets Concurrent Xml Network Svg Test)
    else()
        find_package(Qt${QT_VERSION_MAJOR} REQUIRED COMPONENTS Core Gui Widgets Concurrent Xml Network Svg)
    endif()
    # macOS uses MuPDF exclusively for PDF rendering and export (no Poppler)
    
    # -------------------------------------------------------------------------
    # MuPDF: self-contained static build (preferred)
    # -------------------------------------------------------------------------
    # macos/build-mupdf.sh compiles freetype, harfbuzz, libjpeg, openjpeg,
    # jbig2dec, lcms2, mujs and gumbo into libmupdf-third.a at
    # -mmacosx-version-min=12.0. Nothing from Homebrew ends up in the bundle,
    # which is what allows the deployment target above to be 12.0 -- Homebrew
    # bottles are built for the host OS release and carry minos 14.0.
    set(MUPDF_FOUND FALSE)
    set(MUPDF_STATIC_DIR "${CMAKE_SOURCE_DIR}/macos/mupdf-build")
    
    if(EXISTS "${MUPDF_STATIC_DIR}/lib/libmupdf.a"
       AND EXISTS "${MUPDF_STATIC_DIR}/lib/libmupdf-third.a")
        set(MUPDF_INCLUDE_DIR "${MUPDF_STATIC_DIR}/include")
        # libz stays a system dependency (build-mupdf.sh passes
        # USE_SYSTEM_ZLIB=yes): it ships in the macOS SDK on every supported
        # release, so there is nothing to bundle and no floor to raise.
        set(MUPDF_LIBRARIES
            "${MUPDF_STATIC_DIR}/lib/libmupdf.a"
            "${MUPDF_STATIC_DIR}/lib/libmupdf-third.a"
            z
        )
        set(MUPDF_FOUND TRUE)
        add_compile_definitions(SPEEDYNOTE_MUPDF_EXPORT)
        message(STATUS "✅ MuPDF: self-contained static build")
        message(STATUS "   ${MUPDF_STATIC_DIR}/lib/libmupdf.a")
        message(STATUS "   No Homebrew dylibs will be bundled")
    else()
    
    # -------------------------------------------------------------------------
    # MuPDF: Homebrew fallback
    # -------------------------------------------------------------------------
    # Kept for local development on a machine that already has `brew install
    # mupdf`. A bundle produced this way inherits the Homebrew bottles'
    # deployment target, so it is NOT safe to ship -- run
    # macos/build-mupdf.sh for release builds.
    message(STATUS "MuPDF: no static build at ${MUPDF_STATIC_DIR}")
    message(STATUS "   Falling back to Homebrew (not distributable - run ./macos/build-mupdf.sh)")
    
    find_package(PkgConfig REQUIRED)
    include_directories("${HOMEBREW_PREFIX}/include")
    
    # Homebrew may install MuPDF in different locations depending on version/linking
    set(MUPDF_SEARCH_PATHS
        "${HOMEBREW_PREFIX}/opt/mupdf"      # Homebrew keg-only location (most common)
        "${HOMEBREW_PREFIX}"                 # Direct Homebrew prefix
        "${HOMEBREW_PREFIX}/opt/mupdf-tools" # Alternative package name
    )
    
    foreach(MUPDF_PATH ${MUPDF_SEARCH_PATHS})
        # Check for static library first (preferred for bundling)
        if(EXISTS "${MUPDF_PATH}/lib/libmupdf.a")
            set(MUPDF_INCLUDE_DIR "${MUPDF_PATH}/include")
            set(MUPDF_LIBRARY_MAIN "${MUPDF_PATH}/lib/libmupdf.a")
            set(MUPDF_LIBRARY_THIRD "${MUPDF_PATH}/lib/libmupdf-third.a")
            message(STATUS "✅ MuPDF found (static): ${MUPDF_PATH}")
            set(MUPDF_FOUND TRUE)
            break()
        # Check for shared library as fallback
        elseif(EXISTS "${MUPDF_PATH}/lib/libmupdf.dylib")
            set(MUPDF_INCLUDE_DIR "${MUPDF_PATH}/include")
            set(MUPDF_LIBRARY_MAIN "${MUPDF_PATH}/lib/libmupdf.dylib")
            set(MUPDF_LIBRARY_THIRD "")  # Shared builds don't have -third
            message(STATUS "✅ MuPDF found (shared): ${MUPDF_PATH}")
            set(MUPDF_FOUND TRUE)
            break()
        endif()
    endforeach()
    
    if(MUPDF_FOUND)
        add_compile_definitions(SPEEDYNOTE_MUPDF_EXPORT)
        
        # MuPDF requires these system libraries via pkg-config
        pkg_check_modules(HARFBUZZ REQUIRED IMPORTED_TARGET harfbuzz)
        pkg_check_modules(FREETYPE REQUIRED IMPORTED_TARGET freetype2)
        pkg_check_modules(LIBJPEG REQUIRED IMPORTED_TARGET libjpeg)
        pkg_check_modules(LIBOPENJP2 REQUIRED IMPORTED_TARGET libopenjp2)
        pkg_check_modules(JBIG2DEC QUIET IMPORTED_TARGET jbig2dec)
        pkg_check_modules(GUMBO QUIET IMPORTED_TARGET gumbo)
        pkg_check_modules(ZLIB REQUIRED IMPORTED_TARGET zlib)
        pkg_check_modules(BROTLIDEC QUIET IMPORTED_TARGET libbrotlidec)
        pkg_check_modules(BROTLIENC QUIET IMPORTED_TARGET libbrotlienc)
        
        # Search for mujs in multiple locations
        find_library(MUJS_LIBRARY NAMES mujs 
            PATHS "${HOMEBREW_PREFIX}/lib" "${HOMEBREW_PREFIX}/opt/mujs/lib"
            NO_DEFAULT_PATH)
        
        # Start with main library
        set(MUPDF_LIBRARIES ${MUPDF_LIBRARY_MAIN})
        
        # libmupdf-third.a is optional - Homebrew may bundle deps into main lib
        if(MUPDF_LIBRARY_THIRD AND EXISTS "${MUPDF_LIBRARY_THIRD}")
            list(APPEND MUPDF_LIBRARIES ${MUPDF_LIBRARY_THIRD})
            message(STATUS "   Found mupdf-third: ${MUPDF_LIBRARY_THIRD}")
        endif()
        
        # Add pkg-config dependencies (including zlib and brotli for MuPDF)
        list(APPEND MUPDF_LIBRARIES
            PkgConfig::HARFBUZZ
            PkgConfig::FREETYPE
            PkgConfig::LIBJPEG
            PkgConfig::LIBOPENJP2
            PkgConfig::ZLIB
        )
        if(BROTLIDEC_FOUND)
            list(APPEND MUPDF_LIBRARIES PkgConfig::BROTLIDEC)
            message(STATUS "   Found brotli decoder")
        endif()
        if(BROTLIENC_FOUND)
            list(APPEND MUPDF_LIBRARIES PkgConfig::BROTLIENC)
            message(STATUS "   Found brotli encoder")
        endif()
        if(JBIG2DEC_FOUND)
            list(APPEND MUPDF_LIBRARIES PkgConfig::JBIG2DEC)
        endif()
        if(GUMBO_FOUND)
            list(APPEND MUPDF_LIBRARIES PkgConfig::GUMBO)
        endif()
        if(MUJS_LIBRARY)
            list(APPEND MUPDF_LIBRARIES ${MUJS_LIBRARY})
            message(STATUS "   Found mujs: ${MUJS_LIBRARY}")
        endif()
    else()
        message(STATUS "⚠️ MuPDF not found - PDF export will be disabled")
        message(STATUS "   Searched in:")
        foreach(MUPDF_PATH ${MUPDF_SEARCH_PATHS})
            message(STATUS "     - ${MUPDF_PATH}/lib/libmupdf.a")
            message(STATUS "     - ${MUPDF_PATH}/lib/libmupdf.dylib")
        endforeach()
        message(STATUS "   Build it with: ./macos/build-mupdf.sh (recommended)")
        message(STATUS "   Or install with: brew install mupdf")
    endif()
    
    endif()  # end of MuPDF static-vs-Homebrew selection

    # Add MuPDF include directory if found
    if(MUPDF_FOUND)
        include_directories(${MUPDF_INCLUDE_DIR})
    endif()

    # CPU optimizations
    if(CMAKE_SYSTEM_PROCESSOR MATCHES "arm64|aarch64")
        message(STATUS "🚀 Optimizing for Apple Silicon")
        add_compile_options(-mcpu=apple-m1 -O3 -ffast-math -funroll-loops
            -fomit-frame-pointer -DNDEBUG)
    else()
        message(STATUS "🚀 Optimizing for Intel Mac (Nehalem+)")
        add_compile_options(-march=nehalem -mtune=nehalem -msse4.2 -mpopcnt
            -O3 -ffast-math -funroll-loops -fomit-frame-pointer -DNDEBUG)
    endif()
    
    set(WIN_RESOURCES "")

elseif(ANDROID)
    # =========================================================================
    # Android Configuration
    # =========================================================================
    message(STATUS "🤖 Configuring for Android")
    
    find_package(Qt${QT_VERSION_MAJOR} REQUIRED COMPONENTS Core Gui Widgets Concurrent Xml Network Svg)
    
    # MuPDF paths (cross-compiled separately, per-ABI)
    # ANDROID_ABI is set by the NDK toolchain (arm64-v8a, armeabi-v7a, etc.)
    # Libraries are ABI-specific; headers are shared across all ABIs.
    if(NOT MUPDF_INCLUDE_DIR)
        set(MUPDF_INCLUDE_DIR "${CMAKE_SOURCE_DIR}/android/mupdf-build/include")
    endif()
    if(NOT MUPDF_LIBRARIES)
        set(MUPDF_LIBRARIES
            "${CMAKE_SOURCE_DIR}/android/mupdf-build/${ANDROID_ABI}/lib/libmupdf.a"
            "${CMAKE_SOURCE_DIR}/android/mupdf-build/${ANDROID_ABI}/lib/libmupdf-third.a")
    endif()
    
    include_directories(${CMAKE_CURRENT_BINARY_DIR} ${MUPDF_INCLUDE_DIR})
    
    # Enable MuPDF export on Android (MuPDF is always available on Android)
    add_compile_definitions(SPEEDYNOTE_MUPDF_EXPORT)
    message(STATUS "✅ MuPDF PDF export enabled for Android")
    
    set(WIN_RESOURCES "")

elseif(OHOS)
    # =========================================================================
    # HarmonyOS Configuration
    # =========================================================================
    # Must precede the UNIX branch: CMake reports UNIX for OHOS too, and the
    # Linux branch would otherwise run and demand Qt DBus, pkg-config and a
    # system MuPDF, none of which exist here.
    message(STATUS "🌸 Configuring for HarmonyOS (${OHOS_ARCH})")

    # No DBus: notifications go through Notification Kit rather than
    # org.freedesktop.Notifications. No Test either — the golden-image tests are
    # desktop-only.
    #
    # The three private modules are all for HarmonyWindowSwitch: GuiPrivate for
    # qpa/qplatformnativeinterface.h, which is how it reaches the QPA function that
    # makes a MainWindow a sub-window; HarmonyExtrasPrivate for the startAbility()
    # fallback, Qt shipping that whole module as private API with no public
    # counterpart; and CorePrivate because HarmonyExtras' private headers include
    # QtCore private ones and do not pull them in themselves.
    find_package(Qt${QT_VERSION_MAJOR} REQUIRED COMPONENTS Core Gui Widgets Concurrent Xml Network Svg CorePrivate GuiPrivate HarmonyExtrasPrivate)

    # MuPDF is cross-compiled separately by harmony/build-mupdf.sh. Only
    # arm64-v8a exists, so unlike Android there is no per-ABI directory.
    if(NOT MUPDF_INCLUDE_DIR)
        set(MUPDF_INCLUDE_DIR "${CMAKE_SOURCE_DIR}/harmony/mupdf-build/include")
    endif()
    if(NOT MUPDF_LIBRARIES)
        set(MUPDF_LIBRARIES
            "${CMAKE_SOURCE_DIR}/harmony/mupdf-build/lib/libmupdf.a"
            "${CMAKE_SOURCE_DIR}/harmony/mupdf-build/lib/libmupdf-third.a")
    endif()
    if(NOT EXISTS "${CMAKE_SOURCE_DIR}/harmony/mupdf-build/lib/libmupdf.a")
        message(FATAL_ERROR
            "MuPDF for HarmonyOS not found. Build it with ./harmony/build-mupdf.sh")
    endif()

    include_directories(${CMAKE_CURRENT_BINARY_DIR} ${MUPDF_INCLUDE_DIR})

    add_compile_definitions(SPEEDYNOTE_MUPDF_EXPORT)
    message(STATUS "✅ MuPDF PDF export enabled for HarmonyOS")

    set(WIN_RESOURCES "")

elseif(UNIX)
    # =========================================================================
    # Linux Configuration
    # =========================================================================
    message(STATUS "🐧 Configuring for Linux")
    
    # -------------------------------------------------------------------------
    # As of v1.2.1, SpeedyNote uses MuPDF exclusively on all platforms.
    # This eliminates symbol conflicts between MuPDF and Poppler/OpenJPEG.
    # -------------------------------------------------------------------------
    
    if(ENABLE_DEBUG_OUTPUT)
        find_package(Qt${QT_VERSION_MAJOR} REQUIRED COMPONENTS Core Gui Widgets Concurrent Xml Network DBus Svg Test)
    else()
        find_package(Qt${QT_VERSION_MAJOR} REQUIRED COMPONENTS Core Gui Widgets Concurrent Xml Network DBus Svg)
    endif()
    find_package(PkgConfig REQUIRED)
    # Poppler removed - using MuPDF exclusively for PDF rendering

    # MuPDF for PDF export (prefer dynamic linking)
    # Search in standard paths: /usr/lib, /usr/lib64 (Fedora), /usr/lib/x86_64-linux-gnu (Debian)
    # MUPDF_INCLUDE_DIR can be overridden via -D (e.g. for Flatpak where headers are in /app/include)
    if(NOT MUPDF_INCLUDE_DIR)
        set(MUPDF_INCLUDE_DIR "/usr/include")
    endif()
    
    # First try to find dynamic library (libmupdf.so)
    find_library(MUPDF_LIBRARY_DYNAMIC NAMES libmupdf.so mupdf
        PATHS /usr/lib /usr/lib64 /usr/lib/x86_64-linux-gnu /usr/lib/aarch64-linux-gnu)
    
    if(MUPDF_LIBRARY_DYNAMIC AND NOT MUPDF_LIBRARY_DYNAMIC MATCHES "\\.a$")
        # Found dynamic library
        message(STATUS "✅ MuPDF found for PDF export (dynamic): ${MUPDF_LIBRARY_DYNAMIC}")
        add_compile_definitions(SPEEDYNOTE_MUPDF_EXPORT)
        set(MUPDF_FOUND TRUE)
        
        # Dynamic linking - just need the shared library
        set(MUPDF_LIBRARIES ${MUPDF_LIBRARY_DYNAMIC})
        
        # mujs may also be dynamically linked
        find_library(MUJS_LIBRARY NAMES libmujs.so mujs
            PATHS /usr/lib /usr/lib64 /usr/lib/x86_64-linux-gnu /usr/lib/aarch64-linux-gnu)
        if(MUJS_LIBRARY AND NOT MUJS_LIBRARY MATCHES "\\.a$")
            list(APPEND MUPDF_LIBRARIES ${MUJS_LIBRARY})
            message(STATUS "   Found mujs: ${MUJS_LIBRARY}")
        endif()
        
        message(STATUS "   Note: Requires libmupdf.so at runtime")
    else()
        # No dynamic library found - try static as fallback
        find_library(MUPDF_LIBRARY_STATIC NAMES libmupdf.a
            PATHS /usr/lib /usr/lib64 /usr/lib/x86_64-linux-gnu /usr/lib/aarch64-linux-gnu
            NO_DEFAULT_PATH)
        
        if(MUPDF_LIBRARY_STATIC)
            message(STATUS "✅ MuPDF found for PDF export (static): ${MUPDF_LIBRARY_STATIC}")
            add_compile_definitions(SPEEDYNOTE_MUPDF_EXPORT)
            set(MUPDF_FOUND TRUE)
            
            # Static linking requires additional dependencies
            pkg_check_modules(HARFBUZZ REQUIRED IMPORTED_TARGET harfbuzz)
            pkg_check_modules(FREETYPE REQUIRED IMPORTED_TARGET freetype2)
            pkg_check_modules(LIBJPEG REQUIRED IMPORTED_TARGET libjpeg)
            pkg_check_modules(LIBOPENJP2 REQUIRED IMPORTED_TARGET libopenjp2)
            pkg_check_modules(JBIG2DEC QUIET IMPORTED_TARGET jbig2dec)
            pkg_check_modules(GUMBO QUIET IMPORTED_TARGET gumbo)
            
            find_library(MUPDF_LIBRARY_THIRD NAMES libmupdf-third.a
                PATHS /usr/lib /usr/lib64 /usr/lib/x86_64-linux-gnu /usr/lib/aarch64-linux-gnu
                NO_DEFAULT_PATH)
            find_library(MUJS_LIBRARY NAMES mujs
                PATHS /usr/lib /usr/lib64 /usr/lib/x86_64-linux-gnu /usr/lib/aarch64-linux-gnu)
            
            set(MUPDF_LIBRARIES ${MUPDF_LIBRARY_STATIC})
            if(MUPDF_LIBRARY_THIRD)
                list(APPEND MUPDF_LIBRARIES ${MUPDF_LIBRARY_THIRD})
                message(STATUS "   Found mupdf-third: ${MUPDF_LIBRARY_THIRD}")
            endif()
            
            list(APPEND MUPDF_LIBRARIES
                PkgConfig::HARFBUZZ PkgConfig::FREETYPE PkgConfig::LIBJPEG PkgConfig::LIBOPENJP2
                m pthread z)
            if(JBIG2DEC_FOUND)
                list(APPEND MUPDF_LIBRARIES PkgConfig::JBIG2DEC)
            endif()
            if(GUMBO_FOUND)
                list(APPEND MUPDF_LIBRARIES PkgConfig::GUMBO)
            endif()
            if(MUJS_LIBRARY)
                list(APPEND MUPDF_LIBRARIES ${MUJS_LIBRARY})
                message(STATUS "   Found mujs: ${MUJS_LIBRARY}")
            endif()
        else()
            message(STATUS "⚠️ MuPDF not found - PDF export will be disabled")
            message(STATUS "   Install with: sudo apt install libmupdf-dev (Debian/Ubuntu)")
            message(STATUS "              or: sudo dnf install mupdf-devel (Fedora/RHEL)")
            set(MUPDF_FOUND FALSE)
        endif()
    endif()

    include_directories(${CMAKE_CURRENT_BINARY_DIR} ${MUPDF_INCLUDE_DIR})

    # CPU optimizations
    if(CMAKE_SYSTEM_PROCESSOR MATCHES "x86_64|amd64|AMD64")
        message(STATUS "🚀 Optimizing for x86_64 Linux (Nehalem+)")
        add_compile_options(-march=nehalem -mtune=nehalem -msse4.2 -mpopcnt
            -O3 -ffast-math -funroll-loops -fomit-frame-pointer -DNDEBUG)
    elseif(CMAKE_SYSTEM_PROCESSOR MATCHES "aarch64|arm64")
        message(STATUS "🚀 Optimizing for ARM64 Linux (Cortex-A72)")
        add_compile_options(-march=armv8-a+crc+simd -mtune=cortex-a72
            -O3 -ffast-math -funroll-loops -fomit-frame-pointer -DNDEBUG)
    else()
        message(STATUS "Building for generic Linux (${CMAKE_SYSTEM_PROCESSOR})")
        add_compile_options(-O3 -DNDEBUG)
    endif()
    
    set(WIN_RESOURCES "")
endif()

# ============================================================================
# Third-party Libraries (cross-platform)
# ============================================================================
# miniz: ZIP library for .snbx package export/import (MIT license)
include_directories(${CMAKE_SOURCE_DIR}/thirdparty/miniz)

# ============================================================================
# Translation Files
# Auto-discover all app_*.ts files so new community-contributed languages are
# picked up automatically without requiring changes to this file.
# ============================================================================
file(GLOB TS_FILES "${CMAKE_SOURCE_DIR}/resources/translations/app_*.ts")

# ============================================================================
# QMarkdownTextEdit (bundled library)
# ============================================================================
set(QMARKDOWNTEXTEDIT_SOURCES
        markdown/qmarkdowntextedit.cpp
        markdown/markdownhighlighter.cpp
        markdown/qownlanguagedata.cpp
        markdown/qplaintexteditsearchwidget.cpp
)

if(USE_QT5)
    qt5_wrap_cpp(QMARKDOWNTEXTEDIT_MOC_SOURCES markdown/linenumberarea.h)
    qt5_wrap_ui(QMARKDOWNTEXTEDIT_UI_HEADERS markdown/qplaintexteditsearchwidget.ui)
else()
    qt6_wrap_cpp(QMARKDOWNTEXTEDIT_MOC_SOURCES markdown/linenumberarea.h)
    qt6_wrap_ui(QMARKDOWNTEXTEDIT_UI_HEADERS markdown/qplaintexteditsearchwidget.ui)
endif()

# ============================================================================
# ============================================================================
# Qt translation catalogs (qtbase_<lang>.qm)
# ============================================================================
# These hold the QMessageBox / QFileDialog standard button strings
# (Save / Discard / Cancel / Open / Yes / No / ...). Without them the loader
# in source/Main.cpp falls back to English even when the rest of the UI is
# translated.
#
# Two deploy paths:
#   - Desktop (Windows / macOS / Linux): copied as loose files next to the
#     binary or into share/speedynote/translations via _install_qtbase_translations.
#   - Mobile (iOS / Android): no on-disk filesystem layout to rely on, so we
#     embed the files into the binary via a generated qt_translations.qrc
#     and the loader picks them up from :/qt-translations/.
#
# IMPORTANT: When a new app language is added, also extend the list below,
# the compile.ps1 $supportedQtbase array, and the qtbase_files arrays in
# build-package.sh (helper + spec/PKGBUILD/APKBUILD heredocs).
set(_SUPPORTED_QTBASE_QM
    qtbase_de.qm
    qtbase_es.qm
    qtbase_fr.qm
    qtbase_pt_BR.qm
    qtbase_zh_CN.qm
    qtbase_en.qm
)

set(_QT_TRANSLATIONS_DIR "")
if(TARGET Qt6::qmake)
    get_target_property(_qmake_exe Qt6::qmake IMPORTED_LOCATION)
elseif(TARGET Qt5::qmake)
    get_target_property(_qmake_exe Qt5::qmake IMPORTED_LOCATION)
else()
    set(_qmake_exe "")
endif()
if(_qmake_exe AND EXISTS "${_qmake_exe}")
    execute_process(
        COMMAND "${_qmake_exe}" -query QT_INSTALL_TRANSLATIONS
        OUTPUT_VARIABLE _QT_TRANSLATIONS_DIR
        OUTPUT_STRIP_TRAILING_WHITESPACE
        RESULT_VARIABLE _qmake_query_result
        ERROR_QUIET
    )
    if(NOT _qmake_query_result EQUAL 0)
        set(_QT_TRANSLATIONS_DIR "")
    endif()
endif()

# Helper used by the desktop install section below. Emits one install(FILES)
# rule per existing qtbase_*.qm; missing catalogs are silently skipped.
function(_install_qtbase_translations DEST)
    if(NOT _QT_TRANSLATIONS_DIR)
        return()
    endif()
    foreach(_qm IN LISTS _SUPPORTED_QTBASE_QM)
        if(EXISTS "${_QT_TRANSLATIONS_DIR}/${_qm}")
            install(FILES "${_QT_TRANSLATIONS_DIR}/${_qm}" DESTINATION "${DEST}")
        endif()
    endforeach()
endfunction()

# Mobile builds: embed qtbase_*.qm into the binary via a generated qrc.
# We can't rely on the on-disk paths Main.cpp's loader uses (no /usr/share,
# applicationDirPath() is the app data sandbox, and androiddeployqt's own
# translation bundling only includes the legacy qt_*.qm aggregated catalog
# which lacks the Qt 6 widget strings). The loader checks :/qt-translations
# as a universal fallback so this works on every platform if needed.
set(_QT_TRANSLATIONS_QRC "")
if(IOS OR ANDROID OR OHOS)
    if(_QT_TRANSLATIONS_DIR)
        set(_qrc_body "<RCC>\n  <qresource prefix=\"/qt-translations\">\n")
        set(_qrc_has_files FALSE)
        foreach(_qm IN LISTS _SUPPORTED_QTBASE_QM)
            set(_qm_src "${_QT_TRANSLATIONS_DIR}/${_qm}")
            if(EXISTS "${_qm_src}")
                string(APPEND _qrc_body
                    "    <file alias=\"${_qm}\">${_qm_src}</file>\n")
                set(_qrc_has_files TRUE)
            endif()
        endforeach()
        string(APPEND _qrc_body "  </qresource>\n</RCC>\n")
        if(_qrc_has_files)
            # Two-step write so the qrc mtime only updates when content
            # actually changes, avoiding spurious rcc reruns.
            set(_qrc_tmp "${CMAKE_BINARY_DIR}/qt_translations.qrc.tmp")
            set(_QT_TRANSLATIONS_QRC "${CMAKE_BINARY_DIR}/qt_translations.qrc")
            file(WRITE "${_qrc_tmp}" "${_qrc_body}")
            configure_file("${_qrc_tmp}" "${_QT_TRANSLATIONS_QRC}" COPYONLY)
            message(STATUS "Embedding Qt translations from ${_QT_TRANSLATIONS_DIR} into qt_translations.qrc")
        else()
            message(WARNING "No qtbase_*.qm found in ${_QT_TRANSLATIONS_DIR}; mobile build will render standard buttons in English")
        endif()
    else()
        message(WARNING "Qt translation prefix not discovered; mobile build will render standard buttons in English")
    endif()
endif()

# ============================================================================
# Resources
# ============================================================================
set(RESOURCES resources.qrc markdown/media.qrc)
if(_QT_TRANSLATIONS_QRC)
    list(APPEND RESOURCES "${_QT_TRANSLATIONS_QRC}")
endif()
if(NOT USE_QT5)
    # The styles of the new UI, with their icons
    file(GLOB_RECURSE SN_THEME_FILES CONFIGURE_DEPENDS
        RELATIVE "${CMAKE_CURRENT_SOURCE_DIR}/resources/themes"
        resources/themes/*/style.json resources/themes/*/icons/*.svg)
    set(SN_THEMES_QRC "${CMAKE_CURRENT_BINARY_DIR}/themes.qrc")
    set(_themes "<RCC><qresource prefix=\"/themes\">\n")
    foreach(_file IN LISTS SN_THEME_FILES)
        string(APPEND _themes "<file alias=\"${_file}\">${CMAKE_CURRENT_SOURCE_DIR}/resources/themes/${_file}</file>\n")
    endforeach()
    file(CONFIGURE OUTPUT "${SN_THEMES_QRC}" CONTENT "${_themes}</qresource></RCC>\n" @ONLY)
    list(APPEND RESOURCES "${SN_THEMES_QRC}")
endif()
# The fonts for formulas
file(GLOB_RECURSE SN_FORMULA_FONTS CONFIGURE_DEPENDS
    RELATIVE "${CMAKE_CURRENT_SOURCE_DIR}/thirdparty/microtex" thirdparty/microtex/fonts/*.ttf)
set(SN_FORMULAS_QRC "${CMAKE_CURRENT_BINARY_DIR}/formulas.qrc")
set(_fonts "<RCC><qresource prefix=\"/formulas\">\n")
foreach(_file IN LISTS SN_FORMULA_FONTS)
    string(APPEND _fonts "<file alias=\"${_file}\">${CMAKE_CURRENT_SOURCE_DIR}/thirdparty/microtex/${_file}</file>\n")
endforeach()
file(CONFIGURE OUTPUT "${SN_FORMULAS_QRC}" CONTENT "${_fonts}</qresource></RCC>\n" @ONLY)
list(APPEND RESOURCES "${SN_FORMULAS_QRC}")
if(USE_QT5)
    qt5_add_resources(QRCC_FILES ${RESOURCES})
else()
    qt6_add_resources(QRCC_FILES ${RESOURCES})
endif()

# Whether Qt's private Gui headers are installed (@p header, as included). Some
# distros ship GuiPrivate's CMake config without them: they are a separate
# -private-dev package.
function(sn_check_gui_private header out)
    set(${out} FALSE PARENT_SCOPE)
    set(QT_NO_PRIVATE_MODULE_WARNING ON)
    find_package(Qt${QT_VERSION_MAJOR} QUIET COMPONENTS GuiPrivate)
    if(NOT TARGET Qt${QT_VERSION_MAJOR}::GuiPrivate)
        return()
    endif()
    # The include dirs are generator expressions; pull the paths out.
    get_target_property(_inc Qt${QT_VERSION_MAJOR}::GuiPrivate INTERFACE_INCLUDE_DIRECTORIES)
    string(REGEX MATCHALL "/[^>;]+" _paths "${_inc}")
    foreach(_d IN LISTS _paths)
        if(EXISTS "${_d}/${header}")
            set(${out} TRUE PARENT_SCOPE)
        endif()
    endforeach()
endfunction()

# ============================================================================
# GPU canvas (R3): the renderer in source/viewport/gpu/
# ============================================================================
# AUTO builds it when Qt is new enough and has what it needs; ON makes
# anything missing an error; OFF leaves it out. The CPU renderer is always
# built, and SPEEDYNOTE_RENDERER picks one at run time.
set(SPEEDYNOTE_GPU_CANVAS AUTO CACHE STRING "Build the GPU canvas (AUTO, ON, OFF)")
set_property(CACHE SPEEDYNOTE_GPU_CANVAS PROPERTY STRINGS AUTO ON OFF)
set(SN_GPU_CANVAS FALSE)
if(SPEEDYNOTE_GPU_CANVAS)  # AUTO and ON
    set(_sn_gpu_missing "")
    if(USE_QT5 OR Qt6_VERSION VERSION_LESS 6.9)
        set(_sn_gpu_missing "needs Qt 6.9 or later, found ${Qt${QT_VERSION_MAJOR}_VERSION}")
    else()
        find_package(Qt6 QUIET COMPONENTS ShaderTools)
        sn_check_gui_private(rhi/qrhi.h _sn_have_qrhi)
        if(NOT TARGET Qt6::ShaderTools)
            set(_sn_gpu_missing "needs Qt ShaderTools")
        elseif(NOT _sn_have_qrhi)
            set(_sn_gpu_missing "needs Qt's private Gui headers (rhi/qrhi.h)")
        endif()
    endif()
    if(_sn_gpu_missing STREQUAL "")
        set(SN_GPU_CANVAS TRUE)
        message(STATUS "GPU canvas: ON")
    elseif(SPEEDYNOTE_GPU_CANVAS STREQUAL "AUTO")
        message(STATUS "GPU canvas: OFF (${_sn_gpu_missing})")
    else()
        message(FATAL_ERROR "SPEEDYNOTE_GPU_CANVAS=ON ${_sn_gpu_missing}")
    endif()
else()
    message(STATUS "GPU canvas: OFF (SPEEDYNOTE_GPU_CANVAS=${SPEEDYNOTE_GPU_CANVAS})")
endif()

# The new UI (beta1) and its canvas, in Qt Quick: source/quick/. AUTO builds it when Qt
# has what it needs. Not on macOS, iPadOS and HarmonyOS until it can be used there; tests
# and benchmarks have it.
set(SPEEDYNOTE_QUICK AUTO CACHE STRING "Build the new UI (AUTO, ON, OFF)")
set_property(CACHE SPEEDYNOTE_QUICK PROPERTY STRINGS AUTO ON OFF)
set(SN_QUICK FALSE)
if(SPEEDYNOTE_QUICK AND SN_GPU_CANVAS
   AND (NOT SPEEDYNOTE_QUICK STREQUAL "AUTO" OR ENABLE_DEBUG_OUTPUT OR ENABLE_BENCHMARK
        OR NOT (APPLE OR OHOS)))
    find_package(Qt6 QUIET COMPONENTS Quick QuickPrivate Qml)
    if(TARGET Qt6::QuickPrivate AND TARGET Qt6::Qml)
        set(SN_QUICK TRUE)
    endif()
endif()
if(NOT SN_QUICK AND SPEEDYNOTE_QUICK AND NOT SPEEDYNOTE_QUICK STREQUAL "AUTO")
    message(FATAL_ERROR "SPEEDYNOTE_QUICK=ON needs the GPU canvas and Qt Quick with its private headers")
endif()
message(STATUS "New UI (Qt Quick): ${SN_QUICK}")

# ============================================================================
# Source Files
# ============================================================================

# Core document architecture
set(CORE_SOURCES
    source/core/Page.cpp
    source/strokes/StrokeOutline.cpp
    source/core/PageBackground.cpp
    source/core/AutoSave.cpp
    source/core/BundleSave.cpp
    source/core/Annotations.cpp
    source/core/BundleAssets.cpp
    source/core/DeviceStore.cpp
    source/core/NotebookFile.cpp
    source/core/NotebookUpgrade.cpp
    source/core/Revision.cpp
    source/core/ChangeList.cpp
    source/core/NotebookLock.cpp
    source/sync/ConflictFiles.cpp
    source/sync/MergeRules.cpp
    source/sync/StrokeMerge.cpp
    source/sync/ContainerMerge.cpp
    source/sync/NotebookMerge.cpp
    source/sync/LocalMerge.cpp
    source/sync/FolderMerge.cpp
    source/sync/WebDav.cpp
    source/sync/ServerSync.cpp
    source/core/ContainerFile.cpp
    source/core/PageSnapshot.cpp
    source/core/NotebookHistory.cpp
    source/core/StorageCare.cpp
    source/core/TileReach.cpp
    source/core/NotebookIndex.cpp
    source/core/IndexReader.cpp
    source/core/DocumentSave.cpp
    source/core/DocumentSession.cpp
    source/core/DocumentUndo.cpp
    source/core/Document.cpp
    source/core/DocumentViewport.cpp
    source/viewport/ViewportCamera.cpp
    source/viewport/PageTurner.cpp
    source/viewport/InputRouter.cpp
    source/viewport/InputSystem.cpp
    source/viewport/FingerTracker.cpp
    source/viewport/PenNearby.cpp
    source/viewport/TouchGestures.cpp
    source/core/DocumentViewportScene.cpp
    source/viewport/QPainterCanvasRenderer.cpp
    source/viewport/CanvasSurface.cpp
    source/viewport/CanvasWidget.cpp
    source/viewport/CanvasChoice.cpp
    source/viewport/CanvasWidgets.cpp
    source/viewport/OverlayCaches.cpp
    source/viewport/ContentResidency.cpp
    source/viewport/ContentLoader.cpp
    source/viewport/ObjectLocator.cpp
    source/viewport/tools/StrokeTiles.cpp
    source/viewport/tools/PanController.cpp
    source/viewport/tools/PenController.cpp
    source/viewport/tools/EraserController.cpp
    source/viewport/tools/LaserController.cpp
    source/viewport/tools/DotCursor.cpp
    source/viewport/tools/LassoController.cpp
    source/viewport/tools/ObjectSelectController.cpp
    source/viewport/tools/TextBoxController.cpp
    source/viewport/tools/LinkController.cpp
    source/viewport/tools/HighlighterController.cpp
    source/core/DocumentManager.cpp
    source/core/NotebookLibrary.cpp
    source/library/DeletedNotebooks.cpp
    source/library/NotebookMover.cpp
    source/library/NotesFolders.cpp
    source/library/PlaceNames.cpp
    source/core/MarkdownNote.cpp
    source/core/ShortcutManager.cpp
    source/core/DarkModeUtils.cpp
)

# What the app keeps and offers, without any widgets
set(APP_SOURCES
    source/app/Languages.cpp
    source/app/Settings.cpp
    source/app/ToolState.cpp
    source/app/AppState.cpp
    source/app/Actions.cpp
    source/app/Back.cpp
    source/app/Notebooks.cpp
    source/app/Ocr.cpp
    source/app/Search.cpp
    source/theme/Style.cpp
    source/theme/ThemeManager.cpp
    source/theme/ThemeIcons.cpp
)

# Inserted objects (images, links, etc.)
set(OBJECT_SOURCES
    source/objects/InsertedObject.cpp
    source/objects/ImageObject.cpp
    source/objects/LinkObject.cpp
    source/objects/TextBoxObject.cpp
    source/objects/OcrTextObject.cpp
    source/objects/UnknownObject.cpp
)

# OCR engine abstraction and worker
set(OCR_SOURCES
    source/ocr/OcrEngine.cpp
    source/ocr/OcrWorker.cpp
)
# Platform-agnostic raster OCR pipeline (Phase 4A). Pure Qt; shared base for
# the desktop image-OCR backends (macOS Vision, Linux PaddleOCR/ONNX). No
# backend/option needed yet -- createBest() is unchanged until 4B/4C.
if(NOT ANDROID AND NOT IOS)
    list(APPEND OCR_SOURCES
        source/ocr/OcrStrokeRasterizer.cpp
        source/ocr/engines/RasterOcrEngine.cpp)
endif()
if(SPEEDYNOTE_ENABLE_WINDOWS_INK_OCR)
    list(APPEND OCR_SOURCES source/ocr/engines/WindowsInkOcrEngine.cpp)
    # C++/WinRT headers require C++20 for coroutine support
    set_source_files_properties(source/ocr/engines/WindowsInkOcrEngine.cpp
        PROPERTIES COMPILE_OPTIONS "-std=c++20")
endif()
if(SPEEDYNOTE_ENABLE_MLKIT_INK_OCR)
    list(APPEND OCR_SOURCES source/ocr/engines/MlKitOcrEngine.cpp)
    if(ANDROID)
        list(APPEND OCR_SOURCES source/ocr/engines/MlKitOcrEngine_android.cpp)
    elseif(IOS)
        list(APPEND OCR_SOURCES source/ocr/engines/MlKitOcrEngine_ios.mm)
        set_source_files_properties(source/ocr/engines/MlKitOcrEngine_ios.mm
            PROPERTIES LANGUAGE OBJCXX)
    endif()
endif()
if(SPEEDYNOTE_ENABLE_VISION_OCR)
    # Apple Vision backend (macOS); shares the 4A RasterOcrEngine base above.
    list(APPEND OCR_SOURCES source/ocr/engines/VisionOcrEngine_macos.mm)
    # -Werror=unguarded-availability turns "this API is newer than the
    # deployment target" into a compile error. The VNRecognizeTextRequest use
    # here is macOS 10.15+ and already guarded at runtime via NSClassFromString,
    # but with the deployment target at 12.0 any newly-adopted Vision API would
    # otherwise compile quietly and crash on an older Mac.
    set_source_files_properties(source/ocr/engines/VisionOcrEngine_macos.mm
        PROPERTIES
            LANGUAGE OBJCXX
            COMPILE_OPTIONS "-Werror=unguarded-availability")
endif()
if(SPEEDYNOTE_ENABLE_PADDLE_OCR)
    # PaddleOCR backend (Linux); shares the 4A RasterOcrEngine base above.
    # Plain C++ (no OBJCXX); links the vendored ONNX Runtime in the UNIX block.
    list(APPEND OCR_SOURCES source/ocr/engines/PaddleOcrEngine_linux.cpp)
endif()

# UI components
set(UI_SOURCES
    # Core UI
    source/ui/TabManager.cpp
    source/ui/DebugOverlay.cpp
    source/ui/NotebookPreview.cpp
    source/ui/PagePicture.cpp
    source/ui/ToolbarButtons.cpp
    source/ui/NavigationBar.cpp
    source/ui/Toolbar.cpp
    source/ui/StyleLoader.cpp
    source/ui/MenuPopup.cpp
    source/ui/TabBar.cpp
    source/ui/SplitViewManager.cpp
    source/ui/PageThumbnailModel.cpp
    source/ui/PageThumbnailDelegate.cpp
    source/ui/ThumbnailRenderer.cpp
    # Sidebars
    source/ui/sidebars/LayerPanel.cpp
    source/ui/sidebars/LeftSidebarContainer.cpp
    source/ui/sidebars/OutlinePanel.cpp
    source/ui/sidebars/OutlinePanelTreeWidget.cpp
    source/ui/sidebars/OutlineItemDelegate.cpp
    source/ui/sidebars/NotesTreePanel.cpp
    source/ui/sidebars/NotesTreeWidget.cpp
    source/ui/sidebars/NotesTreeDelegate.cpp
    source/ui/sidebars/PagePanel.cpp
    source/ui/sidebars/PagePanelListView.cpp
    # Widgets
    source/ui/widgets/ColorPresetButton.cpp
    source/ui/widgets/ThicknessPresetButton.cpp
    source/ui/widgets/ToggleButton.cpp
    source/ui/widgets/ModeToggleButton.cpp
    source/ui/widgets/IconPresetButton.cpp
    source/ui/widgets/LinkSlotButton.cpp
    source/ui/widgets/ActionBarButton.cpp
    source/ui/widgets/PageWheelPicker.cpp
    source/ui/widgets/UndoDeleteButton.cpp
    source/ui/widgets/ExportProgressWidget.cpp
    source/ui/widgets/LayerItemWidget.cpp
    source/ui/widgets/LayerPanelPillButton.cpp
    source/ui/widgets/PdfSearchBar.cpp
    source/ui/widgets/ExpandableToolButton.cpp
    source/ui/widgets/ViewportScrollBar.cpp
    # Subtoolbars
    source/ui/subtoolbars/SubToolbar.cpp
    
    source/ui/subtoolbars/PenSubToolbar.cpp
    source/ui/subtoolbars/MarkerSubToolbar.cpp
    source/ui/subtoolbars/LaserSubToolbar.cpp
    source/ui/subtoolbars/EraserSubToolbar.cpp
    source/ui/subtoolbars/HighlighterSubToolbar.cpp
    source/ui/subtoolbars/OcrSubToolbar.cpp
    # Panels
    source/ui/panels/InlineTextBoxEditor.cpp
    source/ui/panels/TextBoxFormatBar.cpp
    source/ui/panels/LinkObjectBar.cpp
    # Action bars
    source/ui/actionbars/ActionBar.cpp
    source/ui/actionbars/ActionBarContainer.cpp
    source/ui/actionbars/LassoActionBar.cpp
    source/ui/actionbars/ObjectSelectActionBar.cpp
    source/ui/actionbars/PagePanelActionBar.cpp
    # Banners
    source/ui/banners/MissingPdfBanner.cpp
    # Launcher
    source/ui/launcher/Launcher.cpp
    source/ui/launcher/LauncherNavButton.cpp
    source/ui/launcher/TimelineModel.cpp
    source/ui/launcher/TimelineDelegate.cpp
    source/ui/launcher/TimelineListView.cpp
    source/ui/launcher/KineticScrollHelper.cpp
    source/ui/launcher/KineticListView.cpp
    source/ui/launcher/NotebookCardDelegate.cpp
    source/ui/launcher/FolderHeaderDelegate.cpp
    source/ui/launcher/SearchModel.cpp
    source/ui/launcher/StarredModel.cpp
    source/ui/launcher/SearchListView.cpp
    source/ui/launcher/StarredListView.cpp
    source/ui/launcher/StarredView.cpp
    source/ui/launcher/SearchView.cpp
    source/ui/launcher/FloatingActionButton.cpp
    source/ui/launcher/FolderPickerDialog.cpp
)

# PDF abstraction layer
# As of v1.2.1, SpeedyNote uses MuPDF exclusively on all platforms:
# - Eliminates symbol conflicts between MuPDF and Poppler/OpenJPEG
# - Consistent rendering across all platforms
# - Faster rendering performance
set(PDF_SOURCES
    source/pdf/PdfProviderFactory.cpp
    source/pdf/MuPdfLocks.cpp
    source/pdf/MuPdfProvider.cpp
    source/pdf/PdfTileCache.cpp
    source/pdf/PdfTileWorker.cpp
    source/pdf/ThreadPdfProviders.cpp
    source/pdf/PdfSearchEngine.cpp
    source/pdf/MuPdfExporter.cpp
    source/pdf/MuPdfCanvasExport.cpp
    source/pdf/CanvasSheets.cpp
    source/pdf/PdfStreams.cpp
    source/pdf/ObjectPdf.cpp
    source/pdf/PdfMaterializer.cpp
)
message(STATUS "   PDF provider: MuPDF (all platforms)")

# Scripted canvas benchmark (2.0 R0/R2). Never enabled in release packaging.
if(ENABLE_BENCHMARK)
    add_compile_definitions(SPEEDYNOTE_BENCH)
    list(APPEND PDF_SOURCES source/bench/ViewportBenchmark.cpp source/bench/ScreenWatch.cpp
         source/bench/BenchStage.cpp
         source/bench/AutoSaveBench.cpp)
    message(STATUS "Canvas benchmark (--bench-pdf): ENABLED")
endif()

# Recording gestures on a device, and playing them in tests (Qt 6 only).
if((ENABLE_INPUT_RECORDER OR ENABLE_DEBUG_OUTPUT) AND NOT USE_QT5)
    if(ENABLE_INPUT_RECORDER)
        add_compile_definitions(SPEEDYNOTE_INPUT_RECORDER)
    endif()
    list(APPEND PDF_SOURCES source/input/InputRecording.cpp source/input/InputStage.cpp
         source/input/InputRecorder.cpp source/input/InputRecorder.h)
endif()

# Formulas: MicroTeX (MIT license, see thirdparty/microtex/README.md) and what makes shapes of it.
# Apart from the rest, as its headers are called common.h or render.h.
file(GLOB_RECURSE SN_MICROTEX_SOURCES CONFIGURE_DEPENDS thirdparty/microtex/src/*.cpp)
add_library(speedynote_formulas OBJECT ${SN_MICROTEX_SOURCES} source/text/Formula.cpp source/text/Formula.h)
set_target_properties(speedynote_formulas PROPERTIES AUTOMOC OFF AUTORCC OFF AUTOUIC OFF POSITION_INDEPENDENT_CODE ON)
target_include_directories(speedynote_formulas PRIVATE thirdparty/microtex/src)
target_link_libraries(speedynote_formulas PRIVATE Qt${QT_VERSION_MAJOR}::Gui)
if(NOT MSVC)
    target_compile_options(speedynote_formulas PRIVATE -fno-fast-math)  # it reckons with infinity
    set_source_files_properties(${SN_MICROTEX_SOURCES} PROPERTIES COMPILE_OPTIONS "-w")
endif()

# Sharing module (cross-platform .snbx package export/import)
# Uses miniz library for ZIP creation/extraction (MIT license, thirdparty/miniz/)
set(SHARING_SOURCES
    source/sharing/NotebookExporter.cpp
    source/sharing/NotebookImporter.cpp
    thirdparty/miniz/miniz.c
)

# Batch operations module (CLI and bulk export/import)
# See docs/private/BATCH_OPERATIONS.md for design documentation
set(BATCH_SOURCES
    source/batch/BatchOperations.cpp
    source/batch/BundleDiscovery.cpp
    source/batch/ExportQueueManager.cpp
)

# CLI module (Desktop only - headless batch operations)
# Mobile platforms (Android/iOS) use launcher UI for batch operations instead.
# HarmonyOS is excluded for a structural reason rather than a UX one: Qt builds
# the app as a shared module loaded by an ArkTS host, so there is no argv-taking
# executable for a command line to attach to.
set(CLI_SOURCES "")
if(NOT ANDROID AND NOT IOS AND NOT OHOS)
    set(CLI_SOURCES
        source/cli/CliParser.cpp
        source/cli/CliProgress.cpp
        source/cli/CliHandler.cpp
        source/cli/CliHistory.cpp
        source/cli/CliPlaces.cpp
        source/cli/CliPlaces.h
        source/cli/CliSync.cpp
        source/cli/CliSignal.cpp
        source/ui/dialogs/BatchImportDialog.cpp  # Desktop-only batch import dialog
    )
elseif(OHOS)
    # HarmonyOS drops the CLI proper but keeps the batch import dialog. That
    # dialog is ordinary Qt widget code and only sits in this list by grouping;
    # 2-in-1 HarmonyOS devices are windowed and pointer-driven, so the desktop
    # import flow is the one that fits them.
    set(CLI_SOURCES
        source/ui/dialogs/BatchImportDialog.cpp
    )
endif()

# Android-specific utilities and UI
set(ANDROID_PLATFORM_SOURCES "")
if(ANDROID)
    set(ANDROID_PLATFORM_SOURCES
        source/android/PdfPickerAndroid.cpp
        source/android/AndroidShareHelper.cpp
        source/android/AndroidServices.cpp
        source/android/SnbxPickerAndroid.cpp
        source/ui/dialogs/SaveDocumentDialog.cpp  # BUG-A002: Touch-friendly save dialog
    )
endif()

# iOS-specific utilities and UI (Objective-C++ .mm files)
set(IOS_PLATFORM_SOURCES "")
if(IOS)
    set(IOS_PLATFORM_SOURCES
        source/ios/PdfPickerIOS.mm
        source/ios/SnbxPickerIOS.mm
        source/ios/IOSShareHelper.mm
        source/ios/IOSPlatformHelper.mm
        source/ios/IOSTouchTracker.mm
        source/ios/IOSServices.mm
        source/ui/dialogs/SaveDocumentDialog.cpp  # Reuse Android's touch-friendly save dialog
    )
    # Enable Objective-C++ compilation for .mm files
    set_source_files_properties(
        source/ios/PdfPickerIOS.mm
        source/ios/SnbxPickerIOS.mm
        source/ios/IOSShareHelper.mm
        source/ios/IOSPlatformHelper.mm
        source/ios/IOSTouchTracker.mm
        source/ios/IOSServices.mm
        PROPERTIES LANGUAGE OBJCXX
    )
endif()

# macOS desktop-specific sources (system menu bar, About dialog).
# Excluded from iOS, Android, Windows, Linux. APPLE is true for both macOS
# and iOS, so the explicit "AND NOT IOS" guard is required.
set(MACOS_PLATFORM_SOURCES "")
if(APPLE AND NOT IOS)
    set(MACOS_PLATFORM_SOURCES
        source/macos/MacMenuBar.cpp
        source/macos/AboutDialog.cpp
    )
endif()

# HarmonyOS-specific utilities and UI. The NAPI/ArkTS bridges that stand in for
# the JNI ones (file picking, sharing, Core Vision Kit OCR) are not written yet;
# for now this only picks up the touch-friendly save dialog that both mobile
# platforms already share.
set(HARMONY_PLATFORM_SOURCES "")
if(OHOS)
    set(HARMONY_PLATFORM_SOURCES
        source/harmony/HarmonyEnvironment.cpp
        source/harmony/HarmonyPdfImport.cpp
        source/harmony/HarmonyPersistentGrant.cpp
        source/harmony/HarmonyServices.cpp
        source/ui/dialogs/SaveDocumentDialog.cpp
    )
endif()

# Cross-platform utilities (Step 3.11: System notifications)
# HarmonyWindowSwitch lives under source/harmony/ because HarmonyOS is the only
# reason it exists, but it carries the shared Launcher/MainWindow switch for every
# platform, so it is built unconditionally.
set(PLATFORM_SOURCES
    source/platform/PlatformServices.cpp
    source/platform/SystemNotification.cpp
    source/harmony/HarmonyWindowSwitch.cpp
)

if(WIN32)
    list(APPEND PLATFORM_SOURCES source/platform/WindowsServices.cpp)
endif()

# Desktop-only sources (tests require Qt::Test, debug builds only)
set(DESKTOP_ONLY_SOURCES "")
# All the tests are in Main.cpp. Optimizing them takes most of the time of a build
if(ENABLE_DEBUG_OUTPUT AND NOT MSVC)
    set_source_files_properties(source/Main.cpp PROPERTIES COMPILE_OPTIONS "-O1")
endif()

if(NOT ANDROID AND NOT IOS AND NOT OHOS AND ENABLE_DEBUG_OUTPUT)
    set(DESKTOP_ONLY_SOURCES
        source/ui/ToolbarButtonTests.cpp
        source/ui/ToolbarButtonTestWidget.cpp
    )
endif()

# ============================================================================
# Main Application Sources
# ============================================================================
set(APP_SOURCES
        source/Main.cpp
        source/MainWindow.cpp
    source/ControlPanelDialog.cpp
    source/ui/dialogs/KeyCaptureDialog.cpp
    source/ui/dialogs/PageRangeSelectDialog.cpp
    source/ui/dialogs/PdfSourcesDialog.cpp
    source/ui/dialogs/CopyPagesToDocDialog.cpp
    source/ui/dialogs/BatchExportDialog.cpp
    source/ui/dialogs/NotebookUpgradeDialog.cpp
    source/ui/dialogs/HistoryDialog.cpp
    source/ui/dialogs/ExportResultsDialog.cpp
    source/ui/dialogs/DocumentSettingsDialog.cpp
    source/text/MarkdownNoteEntry.cpp
    source/text/StyledText.cpp
    $<TARGET_OBJECTS:speedynote_formulas>
    source/ui/MarkdownNotesSidebar.cpp
        ${CORE_SOURCES}
    ${APP_SOURCES}
    ${OBJECT_SOURCES}
    ${OCR_SOURCES}
        ${UI_SOURCES}
        ${PDF_SOURCES}
    ${SHARING_SOURCES}
    ${BATCH_SOURCES}
    ${CLI_SOURCES}
    ${PLATFORM_SOURCES}
    ${ANDROID_PLATFORM_SOURCES}
    ${IOS_PLATFORM_SOURCES}
    ${MACOS_PLATFORM_SOURCES}
    ${HARMONY_PLATFORM_SOURCES}
    ${DESKTOP_ONLY_SOURCES}
        ${QMARKDOWNTEXTEDIT_SOURCES}
    ${QMARKDOWNTEXTEDIT_MOC_SOURCES}
        ${QMARKDOWNTEXTEDIT_UI_HEADERS}
    ${QRCC_FILES}
        ${WIN_RESOURCES}
)

# ============================================================================
# Build Target
# ============================================================================
if(ANDROID)
    if(USE_QT5)
        add_executable(speedynote ${APP_SOURCES})
    else()
        qt_add_executable(speedynote ${APP_SOURCES})
        qt_policy(SET QTP0002 NEW)
    endif()
    
    # Generate AndroidManifest.xml with version from CMake, then point
    # the Android deploy tool at the configured copy.
    set(ANDROID_CONFIGURED_DIR "${CMAKE_CURRENT_BINARY_DIR}/android-configured")
    file(COPY "${CMAKE_SOURCE_DIR}/android/app-resources/"
         DESTINATION "${ANDROID_CONFIGURED_DIR}/")
    configure_file(
        "${CMAKE_SOURCE_DIR}/android/app-resources/AndroidManifest.xml.in"
        "${ANDROID_CONFIGURED_DIR}/AndroidManifest.xml"
        @ONLY)

    set_target_properties(speedynote PROPERTIES
        QT_ANDROID_PACKAGE_SOURCE_DIR "${ANDROID_CONFIGURED_DIR}"
        QT_ANDROID_COMPILE_SDK_VERSION 36
        QT_ANDROID_TARGET_SDK_VERSION 36
        QT_ANDROID_MIN_SDK_VERSION 28
    )
    
    target_include_directories(speedynote PRIVATE
        ${CMAKE_SOURCE_DIR}
        ${CMAKE_SOURCE_DIR}/source
        ${MUPDF_INCLUDE_DIR}
    )

elseif(IOS)
    # Enable Objective-C++ language for .mm files
    enable_language(OBJCXX)
    
    if(USE_QT5)
        add_executable(speedynote ${APP_SOURCES})
    else()
        qt_add_executable(speedynote ${APP_SOURCES})
    endif()
    
    set_target_properties(speedynote PROPERTIES
        MACOSX_BUNDLE TRUE
        MACOSX_BUNDLE_INFO_PLIST "${CMAKE_SOURCE_DIR}/ios/Info.plist"
        MACOSX_BUNDLE_GUI_IDENTIFIER "org.speedynote.speedynote"
        MACOSX_BUNDLE_BUNDLE_VERSION "${PROJECT_VERSION}"
        MACOSX_BUNDLE_SHORT_VERSION_STRING "${PROJECT_VERSION}"
        XCODE_ATTRIBUTE_TARGETED_DEVICE_FAMILY "2"
        XCODE_ATTRIBUTE_PRODUCT_BUNDLE_IDENTIFIER "org.speedynote.speedynote"
        XCODE_ATTRIBUTE_MARKETING_VERSION "${PROJECT_VERSION}"
        XCODE_ATTRIBUTE_CURRENT_PROJECT_VERSION "${PROJECT_VERSION}"
        XCODE_ATTRIBUTE_ASSETCATALOG_COMPILER_APPICON_NAME "AppIcon"
    )

    # App icon asset catalog (generated by ios/generate-icons.sh)
    target_sources(speedynote PRIVATE "${CMAKE_SOURCE_DIR}/ios/Assets.xcassets")
    set_source_files_properties("${CMAKE_SOURCE_DIR}/ios/Assets.xcassets" PROPERTIES
        MACOSX_PACKAGE_LOCATION Resources
    )

    # Code signing: provisioned when DEVELOPMENT_TEAM is set, ad-hoc otherwise.
    # Pass -DDEVELOPMENT_TEAM=XXXXXXXXXX at configure time for real device deployment.
    # Without it, the build uses ad-hoc signing (works for simulator, jailbreak, TrollStore).
    if(DEVELOPMENT_TEAM)
        set_target_properties(speedynote PROPERTIES
            XCODE_ATTRIBUTE_CODE_SIGN_STYLE "Automatic"
            XCODE_ATTRIBUTE_CODE_SIGN_IDENTITY "Apple Development"
            XCODE_ATTRIBUTE_DEVELOPMENT_TEAM "${DEVELOPMENT_TEAM}"
        )
        message(STATUS "iOS signing: Team ${DEVELOPMENT_TEAM} (automatic)")
    else()
        set_target_properties(speedynote PROPERTIES
            XCODE_ATTRIBUTE_CODE_SIGN_STYLE "Manual"
            XCODE_ATTRIBUTE_CODE_SIGN_IDENTITY "-"
            XCODE_ATTRIBUTE_CODE_SIGNING_ALLOWED "NO"
        )
        message(STATUS "iOS signing: ad-hoc (no DEVELOPMENT_TEAM — simulator / jailbreak / TrollStore)")
    endif()
    
    target_include_directories(speedynote PRIVATE
        ${CMAKE_SOURCE_DIR}
        ${CMAKE_SOURCE_DIR}/source
        ${MUPDF_INCLUDE_DIR}
    )

elseif(OHOS)
    # qt_add_executable is mandatory here, not just preferred: on HarmonyOS it
    # emits a shared module (libspeedynote.so) loaded by the generated ArkTS
    # host, plus the *-harmony-deployment-settings.json that harmonydeployqt
    # consumes. Plain add_executable would produce an ELF binary that nothing
    # ever loads, and harmony/build-hap.sh would fail to find its settings file.
    qt_add_executable(speedynote ${APP_SOURCES})
    qt_policy(SET QTP0002 NEW)

    # deviceTypes is deliberately left at Qt's default (phone, tablet, 2in1).
    # Restricting it to "tablet;2in1" crashed the app on a tablet, and it would not
    # buy anything: the restriction was meant to make window.restore() work
    # (QTBUG-148467), but on a tablet that call is refused for being off a PC
    # ("Restore: This is not PC or PcAppInPad, not supported") no matter what the
    # manifest declares. The Launcher/MainWindow switch avoids restore() instead,
    # by never minimising a window. See HarmonyWindowSwitch.

    # App identity. Without these the HAP ships as Qt's template
    # (org.qtproject.example.speedynote, vendor "example", label "speedynote"),
    # which is fine for a toolchain smoke test and not for handing builds to
    # testers: the bundle name is the app's permanent identity -- it fixes the
    # sandbox data path and is what AppGallery ties updates to.
    #
    # Deliberately the same identifier as the Apple platforms use above, rather
    # than the AppStream one (org.speedynote.SpeedyNote): all-lowercase matches
    # HarmonyOS convention and sidesteps any doubt about case handling.
    #
    # APP_NAME is left at its default (the target name). It is not user-visible;
    # harmonydeployqt derives the generated DevEco project directory from it,
    # which harmony/build-hap.sh locates by the lib*-harmonyos glob.

    # One integer that must increase with every release. Same scheme as the
    # template's 1.0.0 -> 1000000, so 1.6.3 -> 1006003. Computed rather than
    # concatenated: pasting the components together would make 1.10.0 sort below
    # 1.6.3 and the platform would refuse the update as a downgrade.
    math(EXPR SPEEDYNOTE_HARMONY_VERSION_CODE
        "${PROJECT_VERSION_MAJOR} * 1000000 + ${PROJECT_VERSION_MINOR} * 1000 + ${PROJECT_VERSION_PATCH}")

    set_target_properties(speedynote PROPERTIES
        QT_HARMONYOS_APP_BUNDLE_NAME "org.speedynote.speedynote"
        QT_HARMONYOS_APP_LABEL "SpeedyNote"
        QT_HARMONYOS_APP_VENDOR "SpeedyNote"
        QT_HARMONYOS_APP_VERSION_NAME "${SPEEDYNOTE_VERSION}"
        QT_HARMONYOS_MODULE_DESCRIPTION "Fast note-taking and PDF annotation"
        QT_HARMONYOS_APP_VERSION_CODE "${SPEEDYNOTE_HARMONY_VERSION_CODE}"
        # A single PNG is enough: harmonydeployqt copies it into both the
        # AppScope and entry media directories and repoints the ability's
        # "$media:layered_image" at it, so the launcher icon comes from here too
        # rather than from the template's foreground/background pair.
        QT_HARMONYOS_APP_ICON "${CMAKE_SOURCE_DIR}/harmony/app-resources/app_icon.png"
    )

    # module.json5 permissions. Qt builds that list from this target's own
    # _qt_harmonyos_permissions property first, then from the linked Qt modules'
    # (the target's entries win on duplicate names). harmonydeployqt turns a
    # literal "reason" into the $string: resource that module.json5 requires.
    #
    # READ_WRITE_DOCUMENTS_DIRECTORY is what makes saving work at all: the
    # sandbox otherwise refuses writes to the user's Documents folder, and
    # QFileDialog will happily return a path there that QFile then cannot open.
    set_property(TARGET speedynote APPEND PROPERTY _qt_harmonyos_permissions
"{
  \"name\" : \"ohos.permission.READ_WRITE_DOCUMENTS_DIRECTORY\",
  \"reason\" : \"Lets SpeedyNote open and save notebooks in your Documents folder.\",
  \"usedScene\" :
  {
    \"abilities\" : [ \"QAbility\" ],
    \"when\" : \"always\"
  }
}")

    # FILE_ACCESS_PERSIST is system_grant at normal level, so declaring it here is
    # the whole of obtaining it: no prompt, no ACL entry in the signing profile.
    # It is what lets HarmonyPersistentGrant ask whether a picked PDF can stay
    # reachable after a restart, which is the only way a sandboxed device can keep
    # referring to a file it cannot name by path.
    set_property(TARGET speedynote APPEND PROPERTY _qt_harmonyos_permissions
"{
  \"name\" : \"ohos.permission.FILE_ACCESS_PERSIST\",
  \"reason\" : \"Lets SpeedyNote reopen the PDFs your notebooks are based on.\",
  \"usedScene\" :
  {
    \"abilities\" : [ \"QAbility\" ],
    \"when\" : \"always\"
  }
}")

    target_include_directories(speedynote PRIVATE
        ${CMAKE_SOURCE_DIR}
        ${CMAKE_SOURCE_DIR}/source
        ${MUPDF_INCLUDE_DIR}
    )

else()
    add_executable(speedynote ${APP_SOURCES})
endif()

# ============================================================================
# Version Defines (single source of truth: the top of this file)
# ============================================================================
target_compile_definitions(speedynote PRIVATE
    APP_VERSION="${SPEEDYNOTE_VERSION}"
    APP_VERSION_MAJOR=${PROJECT_VERSION_MAJOR}
    APP_VERSION_MINOR=${PROJECT_VERSION_MINOR}
    APP_VERSION_PATCH=${PROJECT_VERSION_PATCH}
)
if(SPEEDYNOTE_ENABLE_MLKIT_INK_OCR)
    target_compile_definitions(speedynote PRIVATE SPEEDYNOTE_HAS_MLKIT_INK)
endif()

# ============================================================================
# Translation Compilation (.ts -> .qm)
# ============================================================================
if(WIN32)
    find_program(LRELEASE_EXECUTABLE lrelease PATHS "${QT_PATH}/bin")
else()
    find_program(LRELEASE_EXECUTABLE lrelease PATHS "${QT_PATH}/bin" NO_DEFAULT_PATH)
endif()

if(LRELEASE_EXECUTABLE)
    foreach(_ts ${TS_FILES})
        get_filename_component(_qm ${_ts} NAME_WE)
        set(_qm_file ${CMAKE_CURRENT_BINARY_DIR}/${_qm}.qm)
        add_custom_command(
                OUTPUT ${_qm_file}
                COMMAND ${LRELEASE_EXECUTABLE} ${_ts} -qm ${_qm_file}
                DEPENDS ${_ts}
                COMMENT "Generating ${_qm_file}"
                VERBATIM
        )
        list(APPEND QM_FILES ${_qm_file})
    endforeach()
    add_custom_target(translations ALL DEPENDS ${QM_FILES})
endif()

# ============================================================================
# Link Libraries (Platform-Specific)
# ============================================================================
if(WIN32)
    set(PLATFORM_LIBS
            Qt${QT_VERSION_MAJOR}::Core Qt${QT_VERSION_MAJOR}::Gui Qt${QT_VERSION_MAJOR}::Widgets Qt${QT_VERSION_MAJOR}::Concurrent Qt${QT_VERSION_MAJOR}::Xml Qt${QT_VERSION_MAJOR}::Network Qt${QT_VERSION_MAJOR}::Svg
    )
    if(ENABLE_DEBUG_OUTPUT)
        list(APPEND PLATFORM_LIBS Qt${QT_VERSION_MAJOR}::Test)
    endif()
    
    # MuPDF for PDF rendering and export
    if(MUPDF_FOUND)
        list(APPEND PLATFORM_LIBS ${MUPDF_LIBRARIES})
        message(STATUS "MuPDF: Will link dynamically with: ${MUPDF_LIBRARIES}")
    elseif(USE_QT5)
        message(WARNING "MuPDF not found - PDF features will be unavailable (Qt5 build)")
    else()
        message(FATAL_ERROR "MuPDF is required for PDF support")
    endif()
    if(SPEEDYNOTE_ENABLE_WINDOWS_INK_OCR)
        target_compile_definitions(speedynote PRIVATE SPEEDYNOTE_HAS_WINDOWS_INK)
        list(APPEND PLATFORM_LIBS windowsapp)
    endif()
    target_link_libraries(speedynote ${PLATFORM_LIBS})

elseif(IOS)
    target_link_libraries(speedynote PRIVATE
        Qt${QT_VERSION_MAJOR}::Core Qt${QT_VERSION_MAJOR}::Gui Qt${QT_VERSION_MAJOR}::Widgets Qt${QT_VERSION_MAJOR}::Concurrent Qt${QT_VERSION_MAJOR}::Xml Qt${QT_VERSION_MAJOR}::Network Qt${QT_VERSION_MAJOR}::Svg
        ${MUPDF_LIBRARIES}
        z
        "-framework UIKit"
        "-framework Foundation"
        "-framework CoreGraphics"
        "-framework UniformTypeIdentifiers"
    )
    if(SPEEDYNOTE_ENABLE_MLKIT_INK_OCR)
        set(MLKIT_DIR "${CMAKE_SOURCE_DIR}/ios/mlkit-build")
        if(EXISTS "${MLKIT_DIR}/Frameworks")
            file(GLOB MLKIT_FRAMEWORKS "${MLKIT_DIR}/Frameworks/*.xcframework")
            foreach(fw ${MLKIT_FRAMEWORKS})
                target_link_libraries(speedynote PRIVATE "${fw}")
            endforeach()
            target_include_directories(speedynote PRIVATE "${MLKIT_DIR}/Frameworks")
            target_link_libraries(speedynote PRIVATE "-framework Network")
            # With -ObjC, Apple's linker loads a static framework again each time it
            # is listed. Older versions of CMake list Qt's several times (policy
            # CMP0156, which Qt turns on), and nothing links: "duplicate symbols".
            if(CMAKE_VERSION VERSION_LESS 3.29)
                message(FATAL_ERROR "The iPadOS build with ML Kit needs CMake 3.29 or newer; "
                    "${CMAKE_COMMAND} is ${CMAKE_VERSION}. Update it, then build with --clean.")
            endif()
            target_link_options(speedynote PRIVATE "-ObjC")

            file(GLOB MLKIT_RESOURCE_BUNDLES "${MLKIT_DIR}/Resources/*.bundle")
            foreach(rb ${MLKIT_RESOURCE_BUNDLES})
                get_filename_component(rb_name "${rb}" NAME)
                add_custom_command(TARGET speedynote POST_BUILD
                    COMMAND ${CMAKE_COMMAND} -E copy_directory
                        "${rb}"
                        "$<TARGET_BUNDLE_DIR:speedynote>/${rb_name}"
                    COMMENT "Copying ${rb_name} into app bundle"
                )
            endforeach()
        else()
            message(WARNING "ML Kit frameworks not found at ${MLKIT_DIR}/Frameworks. Run ios/fetch-mlkit.sh first.")
            set(SPEEDYNOTE_ENABLE_MLKIT_INK_OCR OFF CACHE BOOL "" FORCE)
        endif()
    endif()

elseif(APPLE)
    set(PLATFORM_LIBS
            Qt${QT_VERSION_MAJOR}::Core Qt${QT_VERSION_MAJOR}::Gui Qt${QT_VERSION_MAJOR}::Widgets Qt${QT_VERSION_MAJOR}::Concurrent Qt${QT_VERSION_MAJOR}::Xml Qt${QT_VERSION_MAJOR}::Network Qt${QT_VERSION_MAJOR}::Svg
    )
    if(ENABLE_DEBUG_OUTPUT)
        list(APPEND PLATFORM_LIBS Qt${QT_VERSION_MAJOR}::Test)
    endif()
    # MuPDF for PDF rendering and export (macOS uses MuPDF exclusively)
    if(MUPDF_FOUND)
        list(APPEND PLATFORM_LIBS ${MUPDF_LIBRARIES})
        message(STATUS "Linking MuPDF for PDF rendering and export")
    else()
        message(FATAL_ERROR "MuPDF is required for PDF support on macOS. Install with: brew install mupdf")
    endif()
    if(SPEEDYNOTE_ENABLE_VISION_OCR)
        target_compile_definitions(speedynote PRIVATE SPEEDYNOTE_HAS_VISION_OCR)
        list(APPEND PLATFORM_LIBS
            "-framework Vision" "-framework CoreGraphics" "-framework Foundation")
        message(STATUS "Apple Vision OCR: linking Vision/CoreGraphics/Foundation")
    endif()
    target_link_libraries(speedynote ${PLATFORM_LIBS})

elseif(ANDROID)
    target_link_libraries(speedynote PRIVATE
        Qt${QT_VERSION_MAJOR}::Core Qt${QT_VERSION_MAJOR}::Gui Qt${QT_VERSION_MAJOR}::Widgets Qt${QT_VERSION_MAJOR}::Concurrent Qt${QT_VERSION_MAJOR}::Xml Qt${QT_VERSION_MAJOR}::Network Qt${QT_VERSION_MAJOR}::Svg
        ${MUPDF_LIBRARIES}
        log z
    )

elseif(OHOS)
    # Must precede the UNIX branch, which would otherwise link Qt DBus.
    # MuPDF vendors its own zlib (built hidden, see harmony/build-mupdf.sh), so
    # there is no system z here -- unlike Android, which links it explicitly.
    target_link_libraries(speedynote PRIVATE
        Qt${QT_VERSION_MAJOR}::Core Qt${QT_VERSION_MAJOR}::Gui Qt${QT_VERSION_MAJOR}::Widgets Qt${QT_VERSION_MAJOR}::Concurrent Qt${QT_VERSION_MAJOR}::Xml Qt${QT_VERSION_MAJOR}::Network Qt${QT_VERSION_MAJOR}::Svg
        Qt${QT_VERSION_MAJOR}::CorePrivate Qt${QT_VERSION_MAJOR}::GuiPrivate Qt${QT_VERSION_MAJOR}::HarmonyExtrasPrivate
        ${MUPDF_LIBRARIES}
        # Core File Kit: OH_Environment_GetUserDocumentDir() and friends, used by
        # source/harmony/HarmonyEnvironment.cpp to find the user's real Documents
        # folder on 2-in-1 devices. Named without a path because it resolves out
        # of the OHOS sysroot the toolchain file already points at.
        libohenvironment.so
        # Same kit, the other half of source/harmony/: OH_FileShare_* and
        # OH_FileUri_* behind HarmonyPersistentGrant, which asks whether this
        # device can keep access to a picked file across launches.
        libohfileshare.so
        libohfileuri.so
    )

elseif(UNIX)
    set(PLATFORM_LIBS
            Qt${QT_VERSION_MAJOR}::Core Qt${QT_VERSION_MAJOR}::Gui Qt${QT_VERSION_MAJOR}::Widgets Qt${QT_VERSION_MAJOR}::Concurrent Qt${QT_VERSION_MAJOR}::Xml Qt${QT_VERSION_MAJOR}::Network Qt${QT_VERSION_MAJOR}::Svg
            Qt${QT_VERSION_MAJOR}::DBus  # Step 3.11: System notifications via org.freedesktop.Notifications
    )
    # MuPDF for PDF rendering and export (all Linux distributions)
    if(MUPDF_FOUND)
        list(APPEND PLATFORM_LIBS ${MUPDF_LIBRARIES})
        message(STATUS "Linking MuPDF for PDF rendering and export")
    else()
        message(FATAL_ERROR "MuPDF is required for PDF support")
    endif()
    if(ENABLE_DEBUG_OUTPUT)
        list(APPEND PLATFORM_LIBS Qt${QT_VERSION_MAJOR}::Test)
    endif()
    # PaddleOCR raster OCR: vendored ONNX Runtime (CPU EP). ONNXRUNTIME_ROOT was
    # set during the configure-time gating above.
    if(SPEEDYNOTE_ENABLE_PADDLE_OCR)
        target_compile_definitions(speedynote PRIVATE SPEEDYNOTE_HAS_PADDLE_OCR)
        target_include_directories(speedynote PRIVATE "${ONNXRUNTIME_ROOT}/include")
        file(GLOB _ort_so "${ONNXRUNTIME_ROOT}/lib/libonnxruntime.so")
        if(NOT _ort_so)
            file(GLOB _ort_so "${ONNXRUNTIME_ROOT}/lib/libonnxruntime.so.*")
        endif()
        list(GET _ort_so 0 ONNXRUNTIME_LIB)
        list(APPEND PLATFORM_LIBS "${ONNXRUNTIME_LIB}")
        # Resolve the bundled .so next to the install (lib/) at runtime.
        # BUILD_RPATH is set in addition to the auto-generated absolute path to
        # the vendored lib, so local `./build/speedynote` dev runs still work
        # AND the build-tree binary that packaging copies verbatim (deb/apk/
        # arch/rpm never run `cmake --install`) resolves the bundled lib via
        # $ORIGIN/../lib once installed under <prefix>/bin with the lib in
        # <prefix>/lib.
        set_target_properties(speedynote PROPERTIES
            INSTALL_RPATH "$ORIGIN/../lib"
            BUILD_RPATH   "$ORIGIN/../lib"
            BUILD_WITH_INSTALL_RPATH FALSE)
        message(STATUS "PaddleOCR raster OCR: linking ${ONNXRUNTIME_LIB}")
    endif()
    target_link_libraries(speedynote ${PLATFORM_LIBS})
endif()

# GPU canvas (R3). qrhi.h is semi-public API: the binary only runs with the Qt
# minor version it was built with.
if(SN_GPU_CANVAS)
    target_sources(speedynote PRIVATE
        source/viewport/gpu/SceneBackground.cpp
        source/viewport/gpu/InkRibbon.cpp
        source/viewport/gpu/InkMesh.cpp
        source/viewport/gpu/LiveInkMesh.cpp
        source/viewport/gpu/PatternMesh.cpp
        source/viewport/gpu/PictureSource.cpp
        source/viewport/gpu/GpuCanvasRenderer.cpp
        source/viewport/gpu/GpuCanvasPictures.cpp
        source/viewport/gpu/GpuCanvasOverlays.cpp
        source/viewport/gpu/GpuCanvasSurface.cpp
        source/viewport/gpu/GpuDevice.cpp
        source/viewport/gpu/GpuCanvasWindow.cpp
        source/viewport/gpu/CanvasPacer.cpp
        source/viewport/gpu/FramePacer.cpp)
    qt_add_shaders(speedynote "gpu_canvas_shaders"
        PREFIX "/gpu"
        BASE "source/viewport/gpu/shaders"
        FILES
            source/viewport/gpu/shaders/solid.vert
            source/viewport/gpu/shaders/solid.frag
            source/viewport/gpu/shaders/flat.vert
            source/viewport/gpu/shaders/flat.frag
            source/viewport/gpu/shaders/image.vert
            source/viewport/gpu/shaders/image.frag
            source/viewport/gpu/shaders/picture.vert
            source/viewport/gpu/shaders/picture.frag
            source/viewport/gpu/shaders/layer.vert
            source/viewport/gpu/shaders/layer.frag
            source/viewport/gpu/shaders/ink.vert
            source/viewport/gpu/shaders/ink.frag
            source/viewport/gpu/shaders/inkcore.frag
            source/viewport/gpu/shaders/inkturned.vert
            source/viewport/gpu/shaders/shape.vert
            source/viewport/gpu/shaders/shape.frag)
    target_compile_definitions(speedynote PRIVATE SPEEDYNOTE_GPU_CANVAS)
    if(ENABLE_DEBUG_OUTPUT)  # --test-gpu-golden
        target_sources(speedynote PRIVATE source/viewport/gpu/GpuGoldenCompare.cpp)
    endif()
    if(ENABLE_BENCHMARK)  # --bench-ink
        target_sources(speedynote PRIVATE source/bench/GpuInkBench.cpp)
    endif()
    if(ENABLE_DEBUG_OUTPUT OR ENABLE_BENCHMARK)
        target_sources(speedynote PRIVATE source/viewport/gpu/OffscreenCanvas.cpp)
    endif()
    # Match the signature each platform's block above used.
    if(IOS OR ANDROID OR OHOS)
        target_link_libraries(speedynote PRIVATE Qt6::GuiPrivate)
    else()
        target_link_libraries(speedynote Qt6::GuiPrivate)
    endif()
endif()

if(SN_QUICK)
    target_sources(speedynote PRIVATE
        source/quick/CanvasItem.cpp
        source/quick/CanvasItem.h
        source/quick/QuickFrames.cpp
        source/quick/QuickInput.cpp
        source/quick/WordEditor.cpp
        source/quick/QuickWindow.cpp
        source/quick/ui/AppWindow.cpp
        source/quick/ui/AppWindow.h
        source/quick/ui/AppWindowNotebook.cpp
        source/quick/ui/AppWindowSaving.cpp
        source/quick/ui/AppWindowShelf.cpp
        source/quick/ui/AppWindowPanes.cpp
        source/quick/ui/Pane.cpp
        source/quick/ui/Pane.h
        source/quick/ui/FindModel.cpp
        source/quick/ui/FindModel.h
        source/quick/ui/FormFactor.cpp
        source/quick/ui/FormFactor.h
        source/quick/ui/HeadingsModel.cpp
        source/quick/ui/HistoryModel.cpp
        source/quick/ui/NotebookOptions.cpp
        source/quick/ui/PdfsModel.cpp
        source/quick/ui/ScrollModel.cpp
        source/quick/ui/HeadingsModel.h
        source/quick/ui/LayersModel.cpp
        source/quick/ui/LayersModel.h
        source/quick/ui/LibraryModel.cpp
        source/quick/ui/LibraryModel.h
        source/quick/ui/PagePictures.cpp
        source/quick/ui/PagePictures.h
        source/quick/ui/PagesModel.cpp
        source/quick/ui/PagesModel.h
        source/quick/ui/QuickOptions.cpp
        source/quick/ui/QuickOptions.h
        source/quick/ui/QuickTheme.cpp
        source/quick/ui/QuickTheme.h
        source/quick/ui/QuickTools.cpp
        source/quick/ui/QuickTools.h
        source/quick/ui/FormulaPicture.cpp
        source/quick/ui/FormulaPicture.h
        source/quick/ui/QuickCards.cpp
        source/quick/ui/QuickCards.h
        source/quick/ui/NoteText.cpp
        source/quick/ui/NoteText.h
        source/quick/ui/QuickWords.cpp
        source/quick/ui/QuickWords.h
        source/quick/ui/ShadowItem.cpp
        source/quick/ui/ShadowItem.h
        source/quick/ui/CoverMaker.cpp
        source/quick/ui/CoverMaker.h
        source/quick/ui/Shelf.cpp
        source/quick/ui/Shelf.h
        source/quick/ui/SteadyList.h
        source/quick/ui/Talk.cpp
        source/quick/ui/Talk.h)
    file(GLOB SN_QUICK_QML CONFIGURE_DEPENDS
        RELATIVE "${CMAKE_CURRENT_SOURCE_DIR}" source/quick/ui/*.qml source/quick/ui/pens/*.svg)
    qt_add_resources(speedynote "quick_qml" PREFIX "/quick" BASE "source/quick"
        FILES source/quick/CanvasView.qml ${SN_QUICK_QML})
    # Compiled here, or it would be at every start. That takes slow tablets a quarter of a
    # second. Qt uses it if this Qt and the one it runs with are the same, else the text above.
    # (Qt's own function for this is only for modules, with all types declared in QML.)
    if(TARGET Qt6::qmlcachegen)
        set(SN_QMLCACHE "${CMAKE_CURRENT_BINARY_DIR}/qmlcache")
        file(MAKE_DIRECTORY "${SN_QMLCACHE}")
        set(SN_QMLCACHE_PATHS "")
        set(SN_QMLCACHE_CPP "${SN_QMLCACHE}/qmlcache_loader.cpp")
        foreach(file IN LISTS SN_QUICK_QML ITEMS source/quick/CanvasView.qml)
            if(NOT file MATCHES "\\.qml$")
                continue()
            endif()
            string(REPLACE "source/quick/" "/quick/" path "${file}")
            get_filename_component(name "${file}" NAME_WE)
            set(cpp "${SN_QMLCACHE}/${name}_qml.cpp")
            add_custom_command(OUTPUT "${cpp}"
                COMMAND Qt6::qmlcachegen --only-bytecode --resource-path "${path}"
                    -o "${cpp}" "${CMAKE_CURRENT_SOURCE_DIR}/${file}"
                DEPENDS "${file}" Qt6::qmlcachegen VERBATIM)
            list(APPEND SN_QMLCACHE_CPP "${cpp}")
            string(APPEND SN_QMLCACHE_PATHS "${path}\n")
        endforeach()
        file(GENERATE OUTPUT "${SN_QMLCACHE}/paths.rsp" CONTENT "${SN_QMLCACHE_PATHS}")
        add_custom_command(OUTPUT "${SN_QMLCACHE}/qmlcache_loader.cpp"
            COMMAND Qt6::qmlcachegen --resource-name qmlcache_speedynote
                -o "${SN_QMLCACHE}/qmlcache_loader.cpp" "@${SN_QMLCACHE}/paths.rsp"
            DEPENDS "${SN_QMLCACHE}/paths.rsp" Qt6::qmlcachegen VERBATIM)
        set_source_files_properties(${SN_QMLCACHE_CPP} PROPERTIES GENERATED ON SKIP_AUTOGEN ON)
        target_sources(speedynote PRIVATE ${SN_QMLCACHE_CPP})
    endif()
    if(ENABLE_BENCHMARK)
        qt_add_resources(speedynote "bench_qml" PREFIX "/bench" BASE "source/bench"
            FILES source/bench/BenchUi.qml)
    endif()
    # Where static builds look for the QML modules they need
    set_property(TARGET speedynote PROPERTY QT_QML_ROOT_PATH "${CMAKE_CURRENT_SOURCE_DIR}/source/quick")
    target_compile_definitions(speedynote PRIVATE SPEEDYNOTE_QUICK)
    if(IOS OR ANDROID OR OHOS)
        target_link_libraries(speedynote PRIVATE Qt6::Quick Qt6::QuickPrivate Qt6::Qml)
    else()
        target_link_libraries(speedynote Qt6::Quick Qt6::QuickPrivate Qt6::Qml)
    endif()
endif()

# ============================================================================
# Install Targets
# ============================================================================
# Qt's own qtbase_<lang>.qm catalogs are discovered + (on mobile) embedded
# higher up in this file, in the "Qt translation catalogs" section above
# the Resources block. _install_qtbase_translations() is defined there.

if(IOS)
    # iOS: No install targets — packaging is handled by ios/build-deb.sh and
    # ios/build-speedynote.sh. qtbase_*.qm reaches the device via the
    # embedded qt_translations.qrc generated above (see "Qt translation
    # catalogs" section).

elseif(APPLE)
    install(TARGETS speedynote DESTINATION bin)
    if(QM_FILES)
        install(FILES ${QM_FILES} DESTINATION share/speedynote/translations)
    endif()
    file(GLOB RESOURCE_QM_FILES "resources/translations/*.qm")
    if(RESOURCE_QM_FILES)
        install(FILES ${RESOURCE_QM_FILES} DESTINATION share/speedynote/translations)
    endif()
    _install_qtbase_translations(share/speedynote/translations)
    install(FILES resources/icons/mainicon.svg DESTINATION share/speedynote/icons)

elseif(OHOS)
    # Nothing to install: harmonydeployqt stages libspeedynote.so and its
    # dependencies into a generated DevEco project, and hvigor packages the HAP.
    # Translations reach the device through the embedded qt_translations.qrc.

elseif(UNIX AND NOT ANDROID)
    install(TARGETS speedynote DESTINATION bin)
    if(QM_FILES)
        install(FILES ${QM_FILES} DESTINATION share/speedynote/translations)
    endif()
    file(GLOB RESOURCE_QM_FILES "resources/translations/*.qm")
    if(RESOURCE_QM_FILES)
        install(FILES ${RESOURCE_QM_FILES} DESTINATION share/speedynote/translations)
    endif()
    _install_qtbase_translations(share/speedynote/translations)
    # Desktop integration files
    install(FILES data/org.speedynote.SpeedyNote.desktop
            DESTINATION share/applications)
    install(FILES data/org.speedynote.SpeedyNote.metainfo.xml
            DESTINATION share/metainfo)
    install(FILES resources/icons/mainicon.svg
            DESTINATION share/icons/hicolor/scalable/apps
            RENAME org.speedynote.SpeedyNote.svg)
    # PaddleOCR raster OCR: bundle the recognition models + the vendored ONNX
    # Runtime shared library alongside the install (resolved via INSTALL_RPATH).
    if(SPEEDYNOTE_ENABLE_PADDLE_OCR)
        file(GLOB OCR_MODEL_FILES "${CMAKE_SOURCE_DIR}/linux/ocr-models/*.onnx")
        if(OCR_MODEL_FILES)
            install(FILES ${OCR_MODEL_FILES} DESTINATION share/speedynote/ocr-models)
        endif()
        file(GLOB ONNXRUNTIME_SO_FILES "${ONNXRUNTIME_ROOT}/lib/libonnxruntime.so*")
        if(ONNXRUNTIME_SO_FILES)
            install(FILES ${ONNXRUNTIME_SO_FILES} DESTINATION lib)
        endif()
    endif()
endif()

# --bench-pan shown-frame timestamps (R3.2): Wayland wp_presentation feedback.
# Benchmark builds on Linux only; needs wayland-client, wayland-scanner, the
# presentation-time protocol XML and Qt's private Gui headers (for the
# window's wl_surface). Without them the benchmark falls back to paint times.
if(ENABLE_BENCHMARK AND WIN32)
    target_link_libraries(speedynote d3d11 dxgi)  # ScreenWatch
endif()
if(ENABLE_BENCHMARK AND UNIX AND NOT APPLE AND NOT ANDROID AND NOT OHOS)
    pkg_check_modules(SN_WAYLAND_CLIENT QUIET wayland-client)
    find_program(SN_WAYLAND_SCANNER wayland-scanner)
    find_file(SN_PRESENTATION_XML presentation-time.xml
              PATHS /usr/share/wayland-protocols/stable/presentation-time)
    sn_check_gui_private(qpa/qplatformnativeinterface.h _sn_gui_private_ok)
    if(SN_WAYLAND_CLIENT_FOUND AND SN_WAYLAND_SCANNER AND SN_PRESENTATION_XML
       AND _sn_gui_private_ok)
        set(_sn_wp_dir "${CMAKE_CURRENT_BINARY_DIR}/wayland-protocols")
        file(MAKE_DIRECTORY "${_sn_wp_dir}")
        add_custom_command(
            OUTPUT "${_sn_wp_dir}/presentation-time-client-protocol.h"
                   "${_sn_wp_dir}/presentation-time-protocol.c"
            COMMAND ${SN_WAYLAND_SCANNER} client-header "${SN_PRESENTATION_XML}"
                    "${_sn_wp_dir}/presentation-time-client-protocol.h"
            COMMAND ${SN_WAYLAND_SCANNER} private-code "${SN_PRESENTATION_XML}"
                    "${_sn_wp_dir}/presentation-time-protocol.c"
            DEPENDS "${SN_PRESENTATION_XML}")
        target_sources(speedynote PRIVATE
            source/bench/WaylandPresentation.cpp
            "${_sn_wp_dir}/presentation-time-client-protocol.h"
            "${_sn_wp_dir}/presentation-time-protocol.c")
        target_include_directories(speedynote PRIVATE "${_sn_wp_dir}" ${SN_WAYLAND_CLIENT_INCLUDE_DIRS})
        target_link_libraries(speedynote ${SN_WAYLAND_CLIENT_LIBRARIES}  # plain signature, as the Linux block above
                              Qt${QT_VERSION_MAJOR}::GuiPrivate)
        target_compile_definitions(speedynote PRIVATE SPEEDYNOTE_BENCH_WAYLAND)
        message(STATUS "Canvas benchmark: Wayland presentation feedback ENABLED")
    else()
        message(STATUS "Canvas benchmark: Wayland presentation feedback not available "
                       "(needs wayland-client, wayland-scanner, wayland-protocols, Qt GuiPrivate)")
    endif()
endif()
