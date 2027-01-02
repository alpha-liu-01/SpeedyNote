#!/bin/bash
set -e

# SpeedyNote macOS Compilation and Packaging Script
# Supports both Intel (x86_64) and Apple Silicon (arm64)
# Uses MuPDF exclusively for PDF rendering and export

# Colors for output
RED='\033[0;31m'
GREEN='\033[0;32m'
YELLOW='\033[1;33m'
BLUE='\033[0;34m'
CYAN='\033[0;36m'
MAGENTA='\033[0;35m'
NC='\033[0m' # No Color

# Configuration
PKGNAME="SpeedyNote"
APP_BUNDLE="${PKGNAME}.app"
# Single source of truth for the deployment target: feeds both
# -DCMAKE_OSX_DEPLOYMENT_TARGET and LSMinimumSystemVersion in Info.plist.
# Must match CMakeLists.txt and macos/build-mupdf.sh.
MIN_MACOS_VERSION="12.0"

# Command line options
PACKAGE_ONLY=false
FORCE_REBUILD=false
AUTO_DMG=false
INSTALL_CLI=false
SKIP_CLI=false
STRICT=false
QT_CHOICE=""

# ============================================================================
# Usage and Argument Parsing
# ============================================================================

show_usage() {
    echo "Usage: $0 [OPTIONS]"
    echo
    echo "Options:"
    echo "  -p, --package-only   Skip build if executable exists, go straight to packaging"
    echo "  -f, --force          Force rebuild even if executable exists"
    echo "  -d, --dmg            Automatically create DMG without prompting"
    echo "  -c, --cli            Install 'speedynote' CLI command without prompting"
    echo "  --no-cli             Skip CLI installation prompt"
    echo "  --strict             Fail the build if bundle verification finds problems"
    echo "  --qt <which>         Qt to build against:"
    echo "                         aqt     the one that aqtinstall put in ~/Qt"
    echo "                         brew    Homebrew's qt@6; the app then needs a macOS"
    echo "                                 about as new as this one"
    echo "                         <path>  any other, e.g. ~/Qt/6.9.3/macos"
    echo "                       (default: aqt if it is there, else brew)"
    echo "  -h, --help           Show this help message"
    echo
    echo "Environment:"
    echo "  SPEEDYNOTE_QT_PREFIX  The same as --qt <path>, which goes first"
    echo
    echo "Examples:"
    echo "  $0                   # Full build + package (interactive)"
    echo "  $0 -p                # Package only (skip build if speedynote exists)"
    echo "  $0 -p -d -c          # Package + DMG + CLI (no prompts)"
    echo "  $0 -f                # Force full rebuild"
    echo "  $0 --qt brew         # With Homebrew's Qt"
    echo "  $0 -d --no-cli --strict   # What CI runs"
}

parse_arguments() {
    while [[ $# -gt 0 ]]; do
        case $1 in
            -p|--package-only)
                PACKAGE_ONLY=true
                shift
                ;;
            -f|--force)
                FORCE_REBUILD=true
                shift
                ;;
            -d|--dmg)
                AUTO_DMG=true
                shift
                ;;
            -c|--cli)
                INSTALL_CLI=true
                shift
                ;;
            --no-cli)
                SKIP_CLI=true
                shift
                ;;
            --strict)
                STRICT=true
                shift
                ;;
            --qt)
                if [[ $# -lt 2 ]]; then
                    echo -e "${RED}--qt needs aqt, brew or a path${NC}"
                    exit 1
                fi
                QT_CHOICE="$2"
                shift 2
                ;;
            -h|--help)
                show_usage
                exit 0
                ;;
            *)
                echo -e "${RED}Unknown option: $1${NC}"
                show_usage
                exit 1
                ;;
        esac
    done
}

# ============================================================================
# Helper Functions
# ============================================================================

command_exists() {
    command -v "$1" >/dev/null 2>&1
}

# The command that proves a formula's tooling is already usable, whatever
# installed it. CI runners ship cmake and pkg-config outside Homebrew, and on
# Intel (where Homebrew no longer publishes bottles) an unnecessary
# `brew install cmake` means building it from source for an hour.
package_command() {
    case "$1" in
        cmake)      echo "cmake" ;;
        pkg-config) echo "pkg-config" ;;
        *)          echo "" ;;
    esac
}

check_project_directory() {
    if [[ ! -f "CMakeLists.txt" ]]; then
        echo -e "${RED}Error: This doesn't appear to be the SpeedyNote project directory${NC}"
        echo "Please run this script from the SpeedyNote project root directory"
        exit 1
    fi
}

detect_architecture() {
    local arch=$(uname -m)
    case $arch in
        x86_64|amd64)
            echo "x86_64"
            ;;
        arm64|aarch64)
            echo "arm64"
            ;;
        *)
            echo "unknown"
            ;;
    esac
}

get_homebrew_prefix() {
    local arch=$(detect_architecture)
    if [[ "$arch" == "arm64" ]]; then
        echo "/opt/homebrew"
    else
        echo "/usr/local"
    fi
}

# Deployment target recorded in a Mach-O file. vtool reports LC_BUILD_VERSION
# as "minos <ver>" and the older LC_VERSION_MIN_MACOSX as "version <ver>".
macho_minos() {
    vtool -show-build "$1" 2>/dev/null \
        | awk '$1 == "minos" || $1 == "version" { print $2; exit }'
}

# True when version $1 is less than or equal to version $2.
version_le() {
    [[ "$1" == "$2" ]] || [[ "$1" == "$(printf '%s\n%s\n' "$1" "$2" | sort -V | head -1)" ]]
}

# The Qt that aqtinstall put in ~/Qt: 6.9.3, which releases use, else the newest.
find_aqt_qt() {
    local pinned="${HOME}/Qt/6.9.3/macos"
    if [[ -d "${pinned}/lib/cmake/Qt6" ]]; then
        echo "${pinned}"
        return
    fi
    local cmake_dir
    cmake_dir=$(ls -d "${HOME}"/Qt/6.*/macos/lib/cmake/Qt6 2>/dev/null | sort -V | tail -1)
    if [[ -n "$cmake_dir" ]]; then
        echo "${cmake_dir%/lib/cmake/Qt6}"
    fi
}

# Sets SPEEDYNOTE_QT_PREFIX, or unsets it for Homebrew's Qt.
choose_qt() {
    case "$QT_CHOICE" in
        "")
            if [[ -z "${SPEEDYNOTE_QT_PREFIX:-}" ]]; then
                SPEEDYNOTE_QT_PREFIX=$(find_aqt_qt)
            fi
            ;;
        aqt)
            SPEEDYNOTE_QT_PREFIX=$(find_aqt_qt)
            if [[ -z "$SPEEDYNOTE_QT_PREFIX" ]]; then
                echo -e "${RED}Error: no Qt for macOS in ~/Qt${NC}"
                echo "Install it with:"
                echo "  aqt install-qt mac desktop 6.9.3 -m qtshadertools -O ~/Qt"
                exit 1
            fi
            ;;
        brew)
            SPEEDYNOTE_QT_PREFIX=""
            ;;
        *)
            SPEEDYNOTE_QT_PREFIX="${QT_CHOICE%/}"
            ;;
    esac
    if [[ -z "$SPEEDYNOTE_QT_PREFIX" ]]; then
        unset SPEEDYNOTE_QT_PREFIX
        return
    fi
    if [[ ! -d "${SPEEDYNOTE_QT_PREFIX}/lib/cmake/Qt6" ]]; then
        echo -e "${RED}Error: no Qt 6 in ${SPEEDYNOTE_QT_PREFIX}${NC}"
        exit 1
    fi
    export SPEEDYNOTE_QT_PREFIX
}

# Whether build/speedynote was built against the Qt chosen now. Bundling it with
# the frameworks of another one gives an app that does not start.
built_with_chosen_qt() {
    local used=$(sed -n 's/^Qt6_DIR:[A-Z]*=//p' build/CMakeCache.txt 2>/dev/null)
    local chosen="${SPEEDYNOTE_QT_PREFIX:-$(get_homebrew_prefix)}"
    [[ "$used" == "${chosen}/"* ]]
}

# Qt to build against, once choose_qt has run.
get_qt_prefix() {
    if [[ -n "${SPEEDYNOTE_QT_PREFIX:-}" ]]; then
        echo "${SPEEDYNOTE_QT_PREFIX}"
    else
        echo "$(get_homebrew_prefix)/opt/qt@6"
    fi
}

# ============================================================================
# Dependency Management
# ============================================================================

check_homebrew() {
    echo -e "${YELLOW}Checking Homebrew installation...${NC}"
    
    if ! command_exists brew; then
        echo -e "${RED}Error: Homebrew is not installed${NC}"
        echo "Install with: /bin/bash -c \"\$(curl -fsSL https://raw.githubusercontent.com/Homebrew/install/HEAD/install.sh)\""
        exit 1
    fi
    
    echo -e "${GREEN}✓ Homebrew found${NC}"
}

check_and_install_dependencies() {
    echo -e "${YELLOW}Checking required dependencies...${NC}"
    
    local missing_deps=()
    
    # Deliberately short. Notably absent:
    #   gcc     - nothing here or in CMake ever used it, and on Intel (where
    #             Homebrew no longer ships bottles) installing it means a
    #             multi-hour source build.
    #   mupdf   - macos/build-mupdf.sh produces a static build instead; a
    #             Homebrew bottle would drag the deployment floor up to the
    #             OS release it was built on.
    #   librsvg - it only turned the icon into a PNG, which is in the repository
    #             now. On Intel it means building LLVM and Rust from source.
    #   qt@6    - only when SPEEDYNOTE_QT_PREFIX points at a Qt already
    #             installed some other way (see choose_qt).
    local required_packages=(
        "cmake"
        "pkg-config"
    )
    
    if [[ -z "${SPEEDYNOTE_QT_PREFIX:-}" ]]; then
        required_packages+=("qt@6")
    else
        echo -e "${CYAN}  Qt: ${SPEEDYNOTE_QT_PREFIX}${NC}"
    fi
    
    for pkg in "${required_packages[@]}"; do
        local probe=$(package_command "$pkg")
        if [[ -n "$probe" ]] && command_exists "$probe"; then
            continue
        fi
        if ! brew list "$pkg" &>/dev/null; then
            missing_deps+=("$pkg")
        fi
    done
    
    if [[ ${#missing_deps[@]} -eq 0 ]]; then
        echo -e "${GREEN}✓ All dependencies are installed${NC}"
    else
        echo -e "${YELLOW}Missing dependencies: ${missing_deps[*]}${NC}"
        echo -e "${CYAN}Installing missing dependencies...${NC}"
        brew install "${missing_deps[@]}"
        echo -e "${GREEN}✓ Dependencies installed${NC}"
    fi
}

setup_environment() {
    local prefix=$(get_homebrew_prefix)
    local qt_prefix=$(get_qt_prefix)
    
    # Add Qt binaries to PATH for lrelease
    export PATH="${qt_prefix}/bin:$PATH"
    export PKG_CONFIG_PATH="${prefix}/lib/pkgconfig:${qt_prefix}/lib/pkgconfig:$PKG_CONFIG_PATH"
    
    echo -e "${CYAN}Using Homebrew prefix: ${prefix}${NC}"
    echo -e "${CYAN}Using Qt prefix: ${qt_prefix}${NC}"
}

# The canvas needs it. Better to know now than after CMake has begun.
check_gpu_canvas_tools() {
    local qt_prefix=$(get_qt_prefix)

    if [[ -d "${qt_prefix}/lib/cmake/Qt6ShaderTools" ]]; then
        return
    fi
    echo -e "${RED}Error: Qt ShaderTools not found in ${qt_prefix}${NC}"
    echo "The GPU canvas needs it. To add it to the Qt that is there:"
    if [[ -n "${SPEEDYNOTE_QT_PREFIX:-}" ]]; then
        echo "  aqt install-qt mac desktop 6.9.3 -m qtshadertools --noarchives -O ~/Qt"
        echo "(with the version you have, and the folder it is in)"
    else
        echo "  brew install qtshadertools"
        echo "or, if it is installed already:"
        echo "  brew link qtshadertools"
    fi
    exit 1
}

# ============================================================================
# MuPDF (self-contained static build)
# ============================================================================

ensure_mupdf() {
    local static_lib="macos/mupdf-build/lib/libmupdf.a"
    
    if [[ -f "$static_lib" ]]; then
        echo -e "${GREEN}✓ Static MuPDF present: ${static_lib}${NC}"
        return
    fi
    
    echo -e "${YELLOW}Static MuPDF not found — building it now...${NC}"
    echo -e "${CYAN}  This takes ~10-20 minutes the first time, then it is cached on disk.${NC}"
    echo -e "${CYAN}  It is what keeps the bundle free of Homebrew dylibs so the app${NC}"
    echo -e "${CYAN}  can run on macOS ${MIN_MACOS_VERSION}.${NC}"
    
    chmod +x ./macos/build-mupdf.sh
    ./macos/build-mupdf.sh
    
    if [[ ! -f "$static_lib" ]]; then
        echo -e "${RED}Error: macos/build-mupdf.sh did not produce ${static_lib}${NC}"
        exit 1
    fi
}

# ============================================================================
# Build Functions
# ============================================================================

build_project() {
    echo -e "${YELLOW}Building SpeedyNote...${NC}"
    
    local arch=$(detect_architecture)
    echo -e "${CYAN}Detected architecture: ${arch}${NC}"
    
    case $arch in
        "arm64")
            echo -e "${MAGENTA}🍎 Optimization target: Apple Silicon (M1/M2/M3/M4)${NC}"
            ;;
        "x86_64")
            echo -e "${CYAN}🍎 Optimization target: Intel Mac (Nehalem+)${NC}"
            ;;
        *)
            echo -e "${YELLOW}Using generic optimizations${NC}"
            ;;
    esac
    
    # Clean and create build directory
    rm -rf build
    mkdir -p build
    
    # Compile translations if lrelease is available.
    # Glob all app_*.ts so newly-added languages are picked up automatically.
    if command_exists lrelease; then
        echo -e "${YELLOW}Compiling translation files...${NC}"
        lrelease ./resources/translations/app_*.ts 2>/dev/null || true
        cp resources/translations/*.qm build/ 2>/dev/null || true
    fi
    
    cd build
    
    # Configure with CMake.
    # CMAKE_PREFIX_PATH is passed explicitly when SPEEDYNOTE_QT_PREFIX is set
    # so the choice of Qt is unambiguous on the command line, rather than
    # depending on which environment variables CMake happens to consult.
    echo -e "${YELLOW}Configuring build...${NC}"
    local cmake_args=(
        -DCMAKE_BUILD_TYPE=Release
        -DCMAKE_OSX_DEPLOYMENT_TARGET=${MIN_MACOS_VERSION}
        -DSPEEDYNOTE_GPU_CANVAS=ON
    )
    if [[ -n "${SPEEDYNOTE_QT_PREFIX:-}" ]]; then
        cmake_args+=(-DCMAKE_PREFIX_PATH="${SPEEDYNOTE_QT_PREFIX}")
    fi
    cmake "${cmake_args[@]}" ..
    
    # Build with parallel jobs
    local cpu_count=$(sysctl -n hw.ncpu)
    echo -e "${YELLOW}Compiling with ${cpu_count} parallel jobs...${NC}"
    make -j${cpu_count}
    
    if [[ ! -f "speedynote" ]]; then
        echo -e "${RED}Build failed: speedynote executable not found${NC}"
        exit 1
    fi
    
    cd ..
    echo -e "${GREEN}✓ Build successful!${NC}"
}

# ============================================================================
# App Bundle Creation
# ============================================================================

# Numbers only, for Info.plist; tools/version.sh has "-alpha1" too.
get_version() {
    local version=$(grep "project(SpeedyNote VERSION" CMakeLists.txt | sed -n 's/.*VERSION \([0-9.]*\).*/\1/p')
    if [[ -z "$version" ]]; then
        version="1.0.0"
    fi
    echo "$version"
}

create_app_bundle() {
    echo -e "${YELLOW}Creating ${APP_BUNDLE}...${NC}"
    
    local version=$(get_version)
    
    # Clean up any existing bundle
    rm -rf "${APP_BUNDLE}"
    
    # Create app bundle structure
    mkdir -p "${APP_BUNDLE}/Contents/MacOS"
    mkdir -p "${APP_BUNDLE}/Contents/Resources"
    mkdir -p "${APP_BUNDLE}/Contents/Frameworks"
    
    # Copy executable
    cp build/speedynote "${APP_BUNDLE}/Contents/MacOS/"
    # Reads handwriting thoroughly. A program of its own, it needs nothing but the system
    if [[ -f build/thorough/speedynote-thorough ]]; then
        cp build/thorough/speedynote-thorough "${APP_BUNDLE}/Contents/MacOS/"
    fi
    
    # Create macOS icon (.icns)
    echo -e "${CYAN}  → Creating macOS icon...${NC}"
    # sips cannot read SVG, so the icon is in the repository as a PNG too. After
    # changing mainicon.svg, make it again, on a computer with the font Courier New:
    #   rsvg-convert -w 1024 -h 1024 resources/icons/mainicon.svg -o resources/icons/mainicon-1024.png
    local master_png="resources/icons/mainicon-1024.png"
    if [[ -f "$master_png" ]]; then
        local iconset_dir="SpeedyNote.iconset"
        rm -rf "$iconset_dir"
        mkdir -p "$iconset_dir"
        
        # Generate all required icon sizes
        sips -z 16 16     "$master_png" --out "$iconset_dir/icon_16x16.png"     >/dev/null 2>&1
        sips -z 32 32     "$master_png" --out "$iconset_dir/icon_16x16@2x.png"  >/dev/null 2>&1
        sips -z 32 32     "$master_png" --out "$iconset_dir/icon_32x32.png"     >/dev/null 2>&1
        sips -z 64 64     "$master_png" --out "$iconset_dir/icon_32x32@2x.png"  >/dev/null 2>&1
        sips -z 128 128   "$master_png" --out "$iconset_dir/icon_128x128.png"   >/dev/null 2>&1
        sips -z 256 256   "$master_png" --out "$iconset_dir/icon_128x128@2x.png" >/dev/null 2>&1
        sips -z 256 256   "$master_png" --out "$iconset_dir/icon_256x256.png"   >/dev/null 2>&1
        sips -z 512 512   "$master_png" --out "$iconset_dir/icon_256x256@2x.png" >/dev/null 2>&1
        sips -z 512 512   "$master_png" --out "$iconset_dir/icon_512x512.png"   >/dev/null 2>&1
        cp "$master_png"               "$iconset_dir/icon_512x512@2x.png"
        
        iconutil -c icns "$iconset_dir" -o "${APP_BUNDLE}/Contents/Resources/AppIcon.icns" 2>/dev/null || true
        rm -rf "$iconset_dir"
        
        if [[ -f "${APP_BUNDLE}/Contents/Resources/AppIcon.icns" ]]; then
            echo -e "${GREEN}    ✓ Icon created${NC}"
        else
            echo -e "${YELLOW}    ⚠ Icon creation failed — copying SVG as fallback${NC}"
            cp "resources/icons/mainicon.svg" "${APP_BUNDLE}/Contents/Resources/"
        fi
    fi
    
    # Copy translation files
    if [[ -d "build" ]] && ls build/*.qm 1>/dev/null 2>&1; then
        mkdir -p "${APP_BUNDLE}/Contents/Resources/translations"
        cp build/*.qm "${APP_BUNDLE}/Contents/Resources/translations/" 2>/dev/null || true
        echo -e "${CYAN}  → Copied translation files${NC}"
    fi
    
    # Create Info.plist
    cat > "${APP_BUNDLE}/Contents/Info.plist" << EOF
<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0">
<dict>
    <key>CFBundleExecutable</key>
    <string>speedynote</string>
    <key>CFBundleIdentifier</key>
    <string>com.github.alpha-liu-01.SpeedyNote</string>
    <key>CFBundleName</key>
    <string>SpeedyNote</string>
    <key>CFBundleDisplayName</key>
    <string>SpeedyNote</string>
    <key>CFBundleVersion</key>
    <string>${version}</string>
    <key>CFBundleShortVersionString</key>
    <string>${version}</string>
    <key>CFBundlePackageType</key>
    <string>APPL</string>
    <key>CFBundleIconFile</key>
    <string>AppIcon</string>
    <key>NSHighResolutionCapable</key>
    <true/>
    <key>LSMinimumSystemVersion</key>
    <string>${MIN_MACOS_VERSION}</string>
    <key>CFBundleDocumentTypes</key>
    <array>
        <dict>
            <key>CFBundleTypeName</key>
            <string>PDF Document</string>
            <key>CFBundleTypeRole</key>
            <string>Viewer</string>
            <key>LSHandlerRank</key>
            <string>Alternate</string>
            <key>LSItemContentTypes</key>
            <array>
                <string>com.adobe.pdf</string>
            </array>
        </dict>
        <dict>
            <key>CFBundleTypeName</key>
            <string>SpeedyNote Bundle Export</string>
            <key>CFBundleTypeRole</key>
            <string>Editor</string>
            <key>LSHandlerRank</key>
            <string>Owner</string>
            <key>CFBundleTypeExtensions</key>
            <array>
                <string>snbx</string>
            </array>
        </dict>
    </array>
</dict>
</plist>
EOF
    
    echo -e "${GREEN}✓ App bundle structure created${NC}"
}

# ============================================================================
# Recursive Dependency Bundling
# ============================================================================

# Collect all non-system dependencies recursively
collect_dependencies() {
    local binary="$1"
    local deps_file="$2"
    local processed_file="$3"
    
    # Skip if already processed
    if grep -qFx "$binary" "$processed_file" 2>/dev/null; then
        return
    fi
    echo "$binary" >> "$processed_file"
    
    # Get direct dependencies using otool
    local deps=$(otool -L "$binary" 2>/dev/null | tail -n +2 | awk '{print $1}')
    
    for dep in $deps; do
        # Skip system libraries
        if [[ "$dep" == /System/* ]] || [[ "$dep" == /usr/lib/* ]]; then
            continue
        fi
        
        # Skip already-fixed paths
        if [[ "$dep" == "@executable_path"* ]] || [[ "$dep" == "@loader_path"* ]] || [[ "$dep" == "@rpath"* ]]; then
            continue
        fi
        
        # Only process Homebrew/Cellar libraries
        if [[ "$dep" == /usr/local/* ]] || [[ "$dep" == /opt/homebrew/* ]]; then
            # Check if file exists
            if [[ -f "$dep" ]]; then
                # Add to deps file if not already there
                if ! grep -qFx "$dep" "$deps_file" 2>/dev/null; then
                    echo "$dep" >> "$deps_file"
                    # Recursively process this dependency
                    collect_dependencies "$dep" "$deps_file" "$processed_file"
                fi
            fi
        fi
    done
}

bundle_dependencies() {
    local app_path="$1"
    local executable="${app_path}/Contents/MacOS/speedynote"
    local frameworks_dir="${app_path}/Contents/Frameworks"
    
    echo -e "${YELLOW}Bundling dependencies recursively...${NC}"
    
    # Create temp files
    local deps_file=$(mktemp)
    local processed_file=$(mktemp)
    
    # Collect all dependencies recursively
    echo -e "${CYAN}  → Scanning dependencies...${NC}"
    collect_dependencies "$executable" "$deps_file" "$processed_file"
    
    # Also scan any libraries already in Frameworks (from macdeployqt)
    shopt -s nullglob
    for lib in "${frameworks_dir}"/*.dylib "${frameworks_dir}"/*.framework/Versions/*/lib*.dylib; do
        if [[ -f "$lib" ]]; then
            collect_dependencies "$lib" "$deps_file" "$processed_file"
        fi
    done
    shopt -u nullglob
    
    # Count and display
    local dep_count=$(wc -l < "$deps_file" | tr -d ' ')
    echo -e "${CYAN}  → Found ${dep_count} dependencies to bundle${NC}"
    
    # Copy each dependency
    local copied=0
    while IFS= read -r dep; do
        if [[ -n "$dep" ]] && [[ -f "$dep" ]]; then
            local libname=$(basename "$dep")
            
            # Skip if already exists
            if [[ ! -f "${frameworks_dir}/${libname}" ]]; then
                cp "$dep" "${frameworks_dir}/"
                copied=$((copied + 1))
                echo -e "${CYAN}    → ${libname}${NC}"
            fi
        fi
    done < "$deps_file"
    
    rm -f "$deps_file" "$processed_file"
    
    echo -e "${GREEN}  ✓ Copied ${copied} libraries${NC}"
    
    # Fix library paths
    echo -e "${YELLOW}Fixing library paths...${NC}"
    fix_library_paths "$app_path"
}

fix_library_paths() {
    local app_path="$1"
    local executable="${app_path}/Contents/MacOS/speedynote"
    local frameworks_dir="${app_path}/Contents/Frameworks"
    
    echo -e "${CYAN}  → Analyzing library references...${NC}"
    
    # Build a list of all bundled library names for quick lookup
    local bundled_libs=""
    for lib in "${frameworks_dir}"/*.dylib; do
        if [[ -f "$lib" ]]; then
            bundled_libs="$bundled_libs $(basename "$lib")"
        fi
    done
    
    # Fix executable
    echo -e "${CYAN}  → Fixing executable...${NC}"
    local exe_deps=$(otool -L "$executable" 2>/dev/null | tail -n +2 | awk '{print $1}')
    
    for dep in $exe_deps; do
        local libname=$(basename "$dep")
        
        # Skip system libraries
        if [[ "$dep" == /System/* ]] || [[ "$dep" == /usr/lib/* ]]; then
            continue
        fi
        
        # Skip already properly fixed paths
        if [[ "$dep" == "@executable_path/../Frameworks/"* ]]; then
            continue
        fi
        
        # Fix @rpath references if the library is bundled
        if [[ "$dep" == "@rpath/"* ]]; then
            if [[ -f "${frameworks_dir}/${libname}" ]]; then
                install_name_tool -change "$dep" \
                    "@executable_path/../Frameworks/${libname}" "$executable" 2>/dev/null || true
            fi
            continue
        fi
        
        # Fix absolute Homebrew paths
        if [[ -f "${frameworks_dir}/${libname}" ]]; then
            install_name_tool -change "$dep" \
                "@executable_path/../Frameworks/${libname}" "$executable" 2>/dev/null || true
        fi
    done
    
    # Fix each bundled library
    echo -e "${CYAN}  → Fixing bundled libraries...${NC}"
    for lib in "${frameworks_dir}"/*.dylib; do
        if [[ -f "$lib" ]]; then
            local libname=$(basename "$lib")
            
            # Set library's own ID
            install_name_tool -id "@executable_path/../Frameworks/${libname}" "$lib" 2>/dev/null || true
            
            # Get this library's dependencies
            local lib_deps=$(otool -L "$lib" 2>/dev/null | tail -n +2 | awk '{print $1}')
            
            for dep in $lib_deps; do
                local dep_name=$(basename "$dep")
                
                # Skip system libraries
                if [[ "$dep" == /System/* ]] || [[ "$dep" == /usr/lib/* ]]; then
                    continue
                fi
                
                # Skip already properly fixed paths
                if [[ "$dep" == "@executable_path/../Frameworks/"* ]]; then
                    continue
                fi
                
                # Fix @rpath references - this is the key fix!
                if [[ "$dep" == "@rpath/"* ]]; then
                    if [[ -f "${frameworks_dir}/${dep_name}" ]]; then
                        install_name_tool -change "$dep" \
                            "@executable_path/../Frameworks/${dep_name}" "$lib" 2>/dev/null || true
                    fi
                    continue
                fi
                
                # Fix @loader_path references
                if [[ "$dep" == "@loader_path/"* ]]; then
                    if [[ -f "${frameworks_dir}/${dep_name}" ]]; then
                        install_name_tool -change "$dep" \
                            "@executable_path/../Frameworks/${dep_name}" "$lib" 2>/dev/null || true
                    fi
                    continue
                fi
                
                # Fix absolute Homebrew paths
                if [[ -f "${frameworks_dir}/${dep_name}" ]]; then
                    install_name_tool -change "$dep" \
                        "@executable_path/../Frameworks/${dep_name}" "$lib" 2>/dev/null || true
                fi
            done
        fi
    done
    
    # Remove all rpaths from executable that point to external locations
    echo -e "${CYAN}  → Removing external rpaths...${NC}"
    local rpaths=$(otool -l "$executable" 2>/dev/null | grep -A2 LC_RPATH | grep "path " | awk '{print $2}')
    for rpath in $rpaths; do
        if [[ "$rpath" == /usr/local/* ]] || [[ "$rpath" == /opt/homebrew/* ]] || [[ "$rpath" == *Documents* ]] || [[ "$rpath" == *Cellar* ]]; then
            install_name_tool -delete_rpath "$rpath" "$executable" 2>/dev/null || true
        fi
    done
    
    # Also remove rpaths from bundled libraries
    for lib in "${frameworks_dir}"/*.dylib; do
        if [[ -f "$lib" ]]; then
            local lib_rpaths=$(otool -l "$lib" 2>/dev/null | grep -A2 LC_RPATH | grep "path " | awk '{print $2}')
            for rpath in $lib_rpaths; do
                if [[ "$rpath" == /usr/local/* ]] || [[ "$rpath" == /opt/homebrew/* ]] || [[ "$rpath" == *Cellar* ]] || [[ "$rpath" == "../lib" ]]; then
                    install_name_tool -delete_rpath "$rpath" "$lib" 2>/dev/null || true
                fi
            done
        fi
    done
    
    echo -e "${GREEN}  ✓ Library paths fixed${NC}"
}

bundle_qt_frameworks() {
    local app_path="$1"
    local qt_path=$(get_qt_prefix)
    
    echo -e "${YELLOW}Bundling Qt frameworks...${NC}"
    
    # Use macdeployqt if available
    local macdeployqt="${qt_path}/bin/macdeployqt"
    if [[ ! -f "$macdeployqt" ]]; then
        macdeployqt="${qt_path}/bin/macdeployqt6"
    fi
    
    if [[ -f "$macdeployqt" ]]; then
        echo -e "${CYAN}  → Running macdeployqt...${NC}"
        # Filter out misleading "ERROR:" messages from macdeployqt (they're actually debug info about rpaths)
        "$macdeployqt" "$app_path" -qmldir=source/quick -verbose=0 2>&1 | grep -v -E "^ERROR:|using QList" || true
        remove_unused_qt "$app_path"
        echo -e "${GREEN}  ✓ Qt frameworks bundled${NC}"
    else
        echo -e "${YELLOW}  ⚠ macdeployqt not found, skipping Qt framework bundling${NC}"
        echo -e "${YELLOW}    App will require Qt@6 to be installed${NC}"
    fi
}

# macdeployqt copies the whole QtQuick folder: Controls in all their styles,
# dialogs, particles, and the frameworks behind them. The user interface only
# uses "import QtQuick", so everything else goes.
remove_unused_qt() {
    local contents="$1/Contents"
    local frameworks="${contents}/Frameworks"
    local qml="${contents}/Resources/qml"
    [[ -d "${qml}/QtQuick" ]] || return 0

    echo -e "${CYAN}  → Removing the parts of Qt that aren't used...${NC}"
    local entry
    for entry in "${qml}"/QtQuick/*/; do
        rm -rf "${entry%/}"
    done
    rm -rf "${qml}/QtQml/XmlListModel" "${contents}/PlugIns/sqldrivers"
    for entry in "${contents}"/PlugIns/quick/*.dylib; do
        case "$(basename "$entry")" in
            libqmlplugin.dylib|libmodelsplugin.dylib|libworkerscriptplugin.dylib|libqtquick2plugin.dylib) ;;
            *) rm -f "$entry" ;;
        esac
    done

    # Then the frameworks that nothing left over needs.
    local todo needed=" " file name
    todo=$(find "${contents}/MacOS" "${contents}/PlugIns" -type f
           find "$frameworks" -maxdepth 1 -name "*.dylib")
    while [[ -n "$todo" ]]; do
        local next=""
        while IFS= read -r file; do
            for name in $(otool -L "$file" 2>/dev/null | sed -n 's#.*/\(Qt[A-Za-z0-9]*\)\.framework/.*#\1#p' | sort -u); do
                [[ "$needed" == *" $name "* ]] && continue
                needed="${needed}${name} "
                next="${next}${frameworks}/${name}.framework/Versions/A/${name}"$'\n'
            done
        done <<< "$todo"
        todo="${next%$'\n'}"
    done
    # Without a list something went wrong: rather too big than broken.
    [[ "$needed" == *" QtCore "* && "$needed" == *" QtQuick "* ]] || return 0
    for entry in "${frameworks}"/Qt*.framework; do
        name=$(basename "$entry" .framework)
        [[ "$needed" == *" $name "* ]] || rm -rf "$entry"
    done
}

# Ad-hoc code sign the app bundle (required for ARM64 Macs)
codesign_app() {
    local app_path="$1"
    local frameworks_dir="${app_path}/Contents/Frameworks"
    local plugins_dir="${app_path}/Contents/PlugIns"
    
    echo -e "${YELLOW}Code signing app bundle (ad-hoc)...${NC}"
    echo -e "${CYAN}  Note: Required for Apple Silicon Macs${NC}"
    
    # Step 1: Sign all dylibs in Frameworks
    echo -e "${CYAN}  → Signing dylibs...${NC}"
    local dylib_count=0
    for dylib in "${frameworks_dir}"/*.dylib; do
        if [[ -f "$dylib" ]]; then
            codesign --force --sign - --timestamp=none "$dylib" 2>/dev/null
            ((dylib_count++)) || true
        fi
    done
    echo -e "${CYAN}    Signed ${dylib_count} dylibs${NC}"
    
    # Step 2: Sign Qt frameworks (must sign the actual binary inside)
    echo -e "${CYAN}  → Signing Qt frameworks...${NC}"
    local framework_count=0
    for framework in "${frameworks_dir}"/*.framework; do
        if [[ -d "$framework" ]]; then
            local fw_name=$(basename "$framework" .framework)
            local fw_binary="${framework}/Versions/A/${fw_name}"
            
            # Sign the framework binary first
            if [[ -f "$fw_binary" ]]; then
                codesign --force --sign - --timestamp=none "$fw_binary" 2>/dev/null || true
            fi
            
            # Then sign the framework bundle
            codesign --force --sign - --timestamp=none "$framework" 2>/dev/null || true
            ((framework_count++)) || true
        fi
    done
    echo -e "${CYAN}    Signed ${framework_count} frameworks${NC}"
    
    # Step 3: Sign plugins
    if [[ -d "$plugins_dir" ]]; then
        echo -e "${CYAN}  → Signing plugins...${NC}"
        local plugin_count=0
        
        # Sign individual plugin dylibs
        while IFS= read -r -d '' plugin; do
            codesign --force --sign - --timestamp=none "$plugin" 2>/dev/null || true
            ((plugin_count++)) || true
        done < <(find "$plugins_dir" -name "*.dylib" -print0 2>/dev/null)
        
        # Sign plugin bundles
        while IFS= read -r -d '' plugin_bundle; do
            codesign --force --sign - --timestamp=none "$plugin_bundle" 2>/dev/null || true
        done < <(find "$plugins_dir" -name "*.bundle" -o -name "*.plugin" -print0 2>/dev/null)
        
        echo -e "${CYAN}    Signed ${plugin_count} plugins${NC}"
    fi
    
    # Step 4: Sign the main executable, and before it the program beside it
    if [[ -f "${app_path}/Contents/MacOS/speedynote-thorough" ]]; then
        codesign --force --sign - --timestamp=none "${app_path}/Contents/MacOS/speedynote-thorough"
    fi
    echo -e "${CYAN}  → Signing main executable...${NC}"
    codesign --force --sign - --timestamp=none "${app_path}/Contents/MacOS/speedynote"
    
    # Step 5: Sign the entire app bundle (this re-signs everything with proper structure)
    echo -e "${CYAN}  → Signing app bundle...${NC}"
    codesign --force --deep --sign - --timestamp=none "$app_path"
    
    # Verify signature
    echo -e "${CYAN}  → Verifying signature...${NC}"
    if codesign --verify --deep --strict "$app_path" 2>/dev/null; then
        echo -e "${GREEN}  ✓ App signed and verified successfully${NC}"
    else
        echo -e "${YELLOW}  ⚠ Signature verification had warnings${NC}"
        # Show what failed
        codesign --verify --deep --strict --verbose=2 "$app_path" 2>&1 | head -20 || true
    fi
}

# ============================================================================
# DMG Creation
# ============================================================================

create_dmg() {
    local version=$(get_version)
    local arch=$(detect_architecture)
    local dmg_name="${PKGNAME}_v$(tools/version.sh)_macOS_${arch}.dmg"
    
    echo -e "${YELLOW}Creating DMG: ${dmg_name}...${NC}"
    
    # Clean up previous DMG artifacts
    rm -rf dmg_temp "${dmg_name}"
    
    # Create temp directory for DMG contents
    mkdir -p dmg_temp
    
    # Copy the app bundle
    echo -e "${CYAN}  → Copying ${APP_BUNDLE}...${NC}"
    cp -R "${APP_BUNDLE}" dmg_temp/
    
    # Create Applications symlink
    ln -s /Applications dmg_temp/Applications
    
    # Create README
    cat > dmg_temp/README.txt << 'EOF'
SpeedyNote for macOS
====================

Installation:
1. Drag SpeedyNote.app to the Applications folder
2. Double-click to launch

━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━
IMPORTANT: Gatekeeper Security Warning
━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━

If you see "SpeedyNote is damaged and can't be opened"
or a security warning, this is because the app is not
signed with an Apple Developer certificate (it's open
source software).

FIX OPTION 1 - Terminal Command (Recommended):
  Open Terminal and run:
  xattr -cr /Applications/SpeedyNote.app

FIX OPTION 2 - System Settings:
  1. Go to System Settings > Privacy & Security
  2. Scroll down to find the blocked app message
  3. Click "Open Anyway"

━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━

For more information:
https://github.com/alpha-liu-01/SpeedyNote
EOF
    
    # Create DMG
    echo -e "${CYAN}  → Building DMG image...${NC}"
    hdiutil create -volname "SpeedyNote" \
                   -srcfolder dmg_temp \
                   -ov \
                   -format UDZO \
                   -fs HFS+ \
                   "$dmg_name"
    
    # Clean up
    rm -rf dmg_temp
    
    if [[ -f "$dmg_name" ]]; then
        local dmg_size=$(du -sh "$dmg_name" | awk '{print $1}')
        echo -e "${GREEN}✓ DMG created: ${dmg_name} (${dmg_size})${NC}"
    else
        echo -e "${RED}✗ Failed to create DMG${NC}"
        return 1
    fi
}

# ============================================================================
# Verification
# ============================================================================

verify_bundle() {
    local app_path="$1"
    local executable="${app_path}/Contents/MacOS/speedynote"
    local frameworks_dir="${app_path}/Contents/Frameworks"
    
    echo -e "${YELLOW}Verifying bundle...${NC}"
    
    local has_issues=false
    
    # Check executable for unresolved dependencies
    echo -e "${CYAN}  → Checking executable...${NC}"
    local exe_unresolved=$(otool -L "$executable" 2>/dev/null | tail -n +2 | awk '{print $1}' | grep -E "^(/opt/homebrew|/usr/local|/Users)" || true)
    
    if [[ -n "$exe_unresolved" ]]; then
        echo -e "${YELLOW}  ⚠ Executable has unbundled dependencies:${NC}"
        echo "$exe_unresolved" | while read -r dep; do
            echo -e "${RED}      $dep${NC}"
        done
        has_issues=true
    fi
    
    # Check each bundled library
    echo -e "${CYAN}  → Checking bundled libraries...${NC}"
    for lib in "${frameworks_dir}"/*.dylib; do
        if [[ -f "$lib" ]]; then
            local libname=$(basename "$lib")
            local lib_unresolved=$(otool -L "$lib" 2>/dev/null | tail -n +2 | awk '{print $1}' | grep -E "^(/opt/homebrew|/usr/local|/Users)" || true)
            
            if [[ -n "$lib_unresolved" ]]; then
                echo -e "${YELLOW}      ${libname} has unbundled deps:${NC}"
                echo "$lib_unresolved" | while read -r dep; do
                    echo -e "${RED}        $(basename $dep)${NC}"
                done
                has_issues=true
            fi
        fi
    done
    
    # A bundle that still references /opt/homebrew, /usr/local or /Users
    # launches fine on the build machine and fails on everyone else's.
    local strict_failed=false
    
    if [[ "$has_issues" == "false" ]]; then
        echo -e "${GREEN}  ✓ All dependencies appear to be properly bundled${NC}"
    else
        echo -e "${YELLOW}  ⚠ Some dependencies need attention (app may still work)${NC}"
        strict_failed=true
    fi
    
    # ------------------------------------------------------------------------
    # Deployment targets.
    #
    # The path check above cannot catch this: macdeployqt rewrites Homebrew Qt
    # to @executable_path, so a framework built for macOS 14 (or 26) looks
    # perfectly clean while making the bundle unloadable on anything older.
    # dyld refuses to load a dylib whose own minimum is newer than the running
    # system, and Info.plist claims ${MIN_MACOS_VERSION}, so affected users
    # get to launch the app and then watch it fail rather than being told up
    # front that their macOS is too old.
    # ------------------------------------------------------------------------
    echo -e "${CYAN}  → Checking deployment targets...${NC}"
    
    local macho_files=("$executable")
    local f
    while IFS= read -r -d '' f; do
        if file -b "$f" 2>/dev/null | grep -q "Mach-O"; then
            macho_files+=("$f")
        fi
    done < <(find "${frameworks_dir}" "${app_path}/Contents/PlugIns" \
               -type f -print0 2>/dev/null)
    
    local highest="${MIN_MACOS_VERSION}"
    local offenders=()
    for f in "${macho_files[@]}"; do
        local m=$(macho_minos "$f")
        if [[ -z "$m" ]]; then
            continue
        fi
        version_le "$m" "$highest" || highest="$m"
        if ! version_le "$m" "${MIN_MACOS_VERSION}"; then
            offenders+=("$(basename "$f") needs macOS ${m}")
        fi
    done
    
    echo -e "${CYAN}    Mach-O files checked: ${#macho_files[@]}${NC}"
    
    if [[ ${#offenders[@]} -eq 0 ]]; then
        echo -e "${GREEN}  ✓ Bundle runs on macOS ${MIN_MACOS_VERSION} and newer${NC}"
    else
        echo -e "${YELLOW}  ⚠ Bundle actually requires macOS ${highest}, not ${MIN_MACOS_VERSION}:${NC}"
        local shown=0
        local o
        for o in "${offenders[@]}"; do
            if [[ $shown -lt 8 ]]; then
                echo -e "${RED}      ${o}${NC}"
                shown=$((shown + 1))
            fi
        done
        if [[ ${#offenders[@]} -gt 8 ]]; then
            echo -e "${RED}      ... and $(( ${#offenders[@]} - 8 )) more${NC}"
        fi
        echo -e "${YELLOW}    This is almost always Qt: Homebrew's frameworks are built for${NC}"
        echo -e "${YELLOW}    whatever macOS the bottle was made on. Build against a Qt that${NC}"
        echo -e "${YELLOW}    targets macOS ${MIN_MACOS_VERSION}, for example:${NC}"
        echo -e "${YELLOW}      $0 --qt ~/Qt/6.9.3/macos${NC}"
        strict_failed=true
    fi
    
    if [[ "$strict_failed" == "true" ]]; then
        if [[ "$STRICT" == "true" ]]; then
            echo -e "${RED}  ✗ Bundle is not safe to distribute (--strict)${NC}"
            exit 1
        fi
        echo -e "${YELLOW}    Re-run with --strict to make the problems above fatal${NC}"
    fi
    
    # Count bundled libraries
    local lib_count=$(ls -1 "${frameworks_dir}"/*.dylib 2>/dev/null | wc -l | tr -d ' ')
    local framework_count=$(ls -1d "${frameworks_dir}"/*.framework 2>/dev/null | wc -l | tr -d ' ')
    echo -e "${CYAN}  Bundled: ${lib_count} dylibs, ${framework_count} frameworks${NC}"
    
    # Show bundle size
    local bundle_size=$(du -sh "$app_path" | awk '{print $1}')
    echo -e "${CYAN}  Bundle size: ${bundle_size}${NC}"
}

# ============================================================================
# CLI Command Installation
# ============================================================================

install_cli_command() {
    local app_executable
    local cli_path="/usr/local/bin/speedynote"
    
    # Skip if --no-cli flag was provided
    if [[ "$SKIP_CLI" == "true" ]]; then
        return
    fi
    
    # Determine the full path to the executable
    if [[ -d "/Applications/${APP_BUNDLE}" ]]; then
        app_executable="/Applications/${APP_BUNDLE}/Contents/MacOS/speedynote"
    else
        app_executable="$(pwd)/${APP_BUNDLE}/Contents/MacOS/speedynote"
    fi
    
    echo
    
    # Auto-install if --cli flag was provided
    if [[ "$INSTALL_CLI" == "true" ]]; then
        echo -e "${CYAN}Installing CLI command (--cli flag)...${NC}"
    else
        echo -e "${CYAN}Would you like to install the 'speedynote' CLI command? (y/n)${NC}"
        echo -e "${CYAN}  This creates a wrapper in /usr/local/bin for terminal access${NC}"
        read -r response
        
        if [[ ! "$response" =~ ^[Yy]$ ]]; then
            echo -e "${YELLOW}  Skipping CLI installation${NC}"
            return
        fi
    fi
    
    echo -e "${YELLOW}Installing CLI command...${NC}"
    
    # Create /usr/local/bin if it doesn't exist
    if [[ ! -d "/usr/local/bin" ]]; then
        echo -e "${CYAN}  → Creating /usr/local/bin...${NC}"
        sudo mkdir -p /usr/local/bin
    fi
    
    # Remove existing symlink or file
    if [[ -L "$cli_path" ]] || [[ -f "$cli_path" ]]; then
        echo -e "${CYAN}  → Removing existing speedynote command...${NC}"
        sudo rm -f "$cli_path"
    fi
    
    # Create a shell wrapper script (more reliable than symlink for .app bundles)
    echo -e "${CYAN}  → Creating speedynote wrapper script...${NC}"
    
    # Create the wrapper script
    local wrapper_content="#!/bin/bash
# SpeedyNote CLI wrapper
# Enables 'speedynote' command from terminal

APP_PATH=\"${app_executable}\"

# Check if app exists at expected location
if [[ ! -f \"\$APP_PATH\" ]]; then
    # Try Applications folder
    if [[ -f \"/Applications/SpeedyNote.app/Contents/MacOS/speedynote\" ]]; then
        APP_PATH=\"/Applications/SpeedyNote.app/Contents/MacOS/speedynote\"
    else
        echo \"Error: SpeedyNote not found. Please reinstall the application.\" >&2
        exit 1
    fi
fi

exec \"\$APP_PATH\" \"\$@\"
"
    
    # Write the wrapper script
    echo "$wrapper_content" | sudo tee "$cli_path" > /dev/null
    sudo chmod +x "$cli_path"
    
    if [[ -x "$cli_path" ]]; then
        echo -e "${GREEN}  ✓ CLI command installed: ${cli_path}${NC}"
        echo -e "${CYAN}    Usage: speedynote --help${NC}"
    else
        echo -e "${RED}  ✗ Failed to install CLI command${NC}"
    fi
}

# ============================================================================
# Main Execution
# ============================================================================

main() {
    # Parse command line arguments
    parse_arguments "$@"
    choose_qt
    
    echo -e "${BLUE}═══════════════════════════════════════════════${NC}"
    echo -e "${BLUE}   SpeedyNote macOS Build Script${NC}"
    echo -e "${BLUE}═══════════════════════════════════════════════${NC}"
    echo
    
    local arch=$(detect_architecture)
    echo -e "${CYAN}Architecture: ${arch}${NC}"
    echo -e "${CYAN}PDF Provider: MuPDF (rendering + export)${NC}"
    echo
    
    # Step 1: Verify environment
    check_project_directory
    
    # Step 2: Check Homebrew
    check_homebrew
    
    # Step 3: Check and install dependencies
    check_and_install_dependencies
    
    # Step 4: Set up environment
    setup_environment
    
    # Step 5: Build project (or skip if executable exists and --package-only)
    local skip_build=false
    
    if [[ -f "build/speedynote" ]] && ! built_with_chosen_qt; then
        echo -e "${YELLOW}build/speedynote was built with another Qt; building it again${NC}"
        FORCE_REBUILD=true
    fi
    
    if [[ -f "build/speedynote" ]] && [[ "$PACKAGE_ONLY" == "true" ]] && [[ "$FORCE_REBUILD" == "false" ]]; then
        echo -e "${GREEN}✓ Executable found: build/speedynote${NC}"
        echo -e "${CYAN}  Skipping build (--package-only mode)${NC}"
        skip_build=true
    elif [[ -f "build/speedynote" ]] && [[ "$PACKAGE_ONLY" == "false" ]] && [[ "$FORCE_REBUILD" == "false" ]]; then
        echo -e "${YELLOW}Executable already exists: build/speedynote${NC}"
        echo -e "${CYAN}Would you like to rebuild? (y/n)${NC}"
        read -r response
        if [[ ! "$response" =~ ^[Yy]$ ]]; then
            echo -e "${CYAN}  Skipping build, using existing executable${NC}"
            skip_build=true
        fi
    fi
    
    if [[ "$skip_build" == "false" ]]; then
        check_gpu_canvas_tools
        # Static MuPDF must exist before CMake configures, since that is what
        # it looks for first (falling back to Homebrew otherwise).
        ensure_mupdf
        build_project
    fi
    
    # Step 6: Create app bundle
    create_app_bundle
    
    # Step 7: Bundle Qt frameworks (using macdeployqt)
    bundle_qt_frameworks "${APP_BUNDLE}"
    
    # Step 8: Bundle additional dependencies (MuPDF and its deps)
    bundle_dependencies "${APP_BUNDLE}"
    
    # Step 9: Code sign the app (ad-hoc signing for Gatekeeper)
    codesign_app "${APP_BUNDLE}"
    
    # Step 10: Verify bundle
    verify_bundle "${APP_BUNDLE}"
    
    # Step 11: Install CLI command
    install_cli_command
    
    # Step 12: DMG creation
    echo
    if [[ "$AUTO_DMG" == "true" ]]; then
        create_dmg
    else
        echo -e "${CYAN}Would you like to create a distributable DMG? (y/n)${NC}"
        read -r response
        if [[ "$response" =~ ^[Yy]$ ]]; then
            create_dmg
        fi
    fi
    
    echo
    echo -e "${GREEN}═══════════════════════════════════════════════${NC}"
    echo -e "${GREEN}  Build completed successfully!${NC}"
    echo -e "${GREEN}═══════════════════════════════════════════════${NC}"
    echo
    echo -e "${CYAN}To run SpeedyNote:${NC}"
    echo -e "  ${YELLOW}open ${APP_BUNDLE}${NC}"
    echo -e "  ${YELLOW}or: ./${APP_BUNDLE}/Contents/MacOS/speedynote${NC}"
    if [[ -L "/usr/local/bin/speedynote" ]] || [[ -f "/usr/local/bin/speedynote" ]]; then
        echo
        echo -e "${CYAN}CLI commands available:${NC}"
        echo -e "  ${YELLOW}speedynote --help${NC}"
        echo -e "  ${YELLOW}speedynote export-pdf <notebook.snb> -o output.pdf${NC}"
    fi
    echo
}

# Run main function
main "$@"
