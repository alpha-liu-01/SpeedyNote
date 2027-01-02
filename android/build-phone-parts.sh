#!/bin/bash
# =============================================================================
# What makes "Read thoroughly" faster on phones (arm64-v8a)
# =============================================================================
# Turnip, Mesa's Vulkan driver for Adreno graphics, built from Mesa's source: only
# the program that reads uses it (source/thorough/PhoneVulkan.cpp). And llama.cpp's
# parts for Qualcomm's NPU, from its official release: building them needs
# Qualcomm's own tools. Every download has its checksum here.
#
# Run inside the Docker container:
#   ./android/build-phone-parts.sh
#
# Output:
#   android/phone-parts/arm64-v8a/*.so
#   android/phone-parts/include/vulkan/*
#
# The llama.cpp release has to be the one in thirdparty/llama/VERSION.
# =============================================================================
set -e

SCRIPT_DIR="$(cd "$(dirname "$0")" && pwd)"
PARTS="${SCRIPT_DIR}/phone-parts"
WORK="${PARTS}/work"
TOOLS="${ANDROID_NDK_ROOT:?Run this inside the Docker container}/toolchains/llvm/prebuilt/linux-x86_64/bin"

MESA=26.3.3
MESA_SHA=36d5dd6f96244ceb3ab27e93cd20da63c8c57800151d032955d4d7adc81df025
GLSLANG=16.3.0
GLSLANG_SHA=efff5a15258dce1ca2d323bf64c974f5fca03778174615dbc30c8d36db645bf5
HEADERS=1.4.372
HEADERS_SHA=836b7b577972bbc7b263a0f42471dae3763f73b1c9936c07995abf53daaaa182
LLAMA=b13876
LLAMA_SHA=6763e02d5b2cfc8d7025ca797f60245e9b39d9ac99597e0c14d14f8ee0e23da4

if [ "$(head -n 1 "${SCRIPT_DIR}/../thirdparty/llama/VERSION")" != "${LLAMA}" ]; then
    echo "ERROR: thirdparty/llama is another version than ${LLAMA}. Change LLAMA and LLAMA_SHA here."
    exit 1
fi
if ! command -v meson > /dev/null || ! command -v bison > /dev/null; then
    echo "ERROR: meson or bison not found. Rebuild the Docker image: ./android/docker-build.sh"
    exit 1
fi

# fetch <address> <file> <sha256>
fetch() {
    [ -f "${WORK}/$2" ] || curl -fL --retry 3 -o "${WORK}/$2" "$1"
    echo "$3  ${WORK}/$2" | sha256sum -c -
}

mkdir -p "${WORK}" "${PARTS}/arm64-v8a" "${PARTS}/include"
fetch "https://archive.mesa3d.org/mesa-${MESA}.tar.xz" mesa.tar.xz ${MESA_SHA}
fetch "https://github.com/KhronosGroup/glslang/archive/refs/tags/${GLSLANG}.tar.gz" glslang.tar.gz ${GLSLANG_SHA}
fetch "https://github.com/KhronosGroup/Vulkan-Headers/archive/refs/tags/v${HEADERS}.tar.gz" headers.tar.gz ${HEADERS_SHA}
fetch "https://github.com/ggml-org/llama.cpp/releases/download/${LLAMA}/llama-${LLAMA}-bin-android-arm64-snapdragon.tar.gz" npu.tar.gz ${LLAMA_SHA}

echo "=== Vulkan's headers ==="
tar -xzf "${WORK}/headers.tar.gz" -C "${PARTS}/include" --strip-components=2 "Vulkan-Headers-${HEADERS}/include"

echo "=== The parts for the NPU ==="
# v73: Snapdragon 8 Gen 2, v75: 8 Gen 3, v79: 8 Elite, v81: 8 Elite Gen 5
mkdir -p "${WORK}/npu"
tar -xzf "${WORK}/npu.tar.gz" -C "${WORK}/npu" --strip-components=1
for part in htp-v73 htp-v75 htp-v79 htp-v81; do
    cp "$(find "${WORK}/npu" -name "libggml-${part}.so" | head -n 1)" "${PARTS}/arm64-v8a/"
done
# With a name that ggml doesn't look for: our program decides by the chip whether to load it
cp "$(find "${WORK}/npu" -name libggml-hexagon.so | head -n 1)" "${PARTS}/arm64-v8a/libspeedynote-npu.so"

echo "=== glslang, which Mesa is built with (Ubuntu's is too old) ==="
if [ ! -x "${WORK}/glslang/bin/glslangValidator" ]; then
    tar -xzf "${WORK}/glslang.tar.gz" -C "${WORK}"
    cmake -S "${WORK}/glslang-${GLSLANG}" -B "${WORK}/glslang-build" -G Ninja -DCMAKE_BUILD_TYPE=Release \
        -DENABLE_OPT=OFF -DGLSLANG_TESTS=OFF -DCMAKE_INSTALL_PREFIX="${WORK}/glslang"
    ninja -C "${WORK}/glslang-build" ${JOBS:+-j ${JOBS}} install
fi
# And the Python that meson came with, which has the modules that Mesa needs
export PATH="${WORK}/glslang/bin:$(dirname "$(readlink -f "$(command -v meson)")"):${PATH}"

echo "=== Turnip ==="
if [ ! -d "${WORK}/mesa-${MESA}" ]; then
    mkdir -p "${WORK}/new"
    tar -xJf "${WORK}/mesa.tar.xz" -C "${WORK}/new"
    patch -d "${WORK}/new/mesa-${MESA}" -p1 < "${SCRIPT_DIR}/turnip-adreno-825.patch"
    mv "${WORK}/new/mesa-${MESA}" "${WORK}/"
fi
cat > "${WORK}/cross.ini" <<EOF
[binaries]
ar = '${TOOLS}/llvm-ar'
c = '${TOOLS}/aarch64-linux-android29-clang'
cpp = ['${TOOLS}/aarch64-linux-android29-clang++', '-fno-exceptions', '-fno-unwind-tables', '-fno-asynchronous-unwind-tables', '-static-libstdc++', '-Wno-c++11-narrowing']
strip = '${TOOLS}/llvm-strip'
pkg-config = ['env', 'PKG_CONFIG_LIBDIR=/nothing', '/usr/bin/pkg-config']
[built-in options]
c_args = ['-w']
cpp_args = ['-w']
c_link_args = ['-Wl,-z,max-page-size=16384']
cpp_link_args = ['-Wl,-z,max-page-size=16384']
[host_machine]
system = 'android'
cpu_family = 'aarch64'
cpu = 'armv8'
endian = 'little'
EOF
cd "${WORK}/mesa-${MESA}"
[ -f "${WORK}/mesa/build.ninja" ] || meson setup "${WORK}/mesa" --cross-file "${WORK}/cross.ini" \
    -Dbuildtype=release -Db_ndebug=true -Dplatforms=android -Dplatform-sdk-version=29 -Dandroid-stub=true \
    -Dvulkan-drivers=freedreno -Dfreedreno-kmds=kgsl -Dgallium-drivers= \
    -Dllvm=disabled -Degl=disabled -Dgbm=disabled -Dglx=disabled -Dopengl=false -Dgles1=disabled -Dgles2=disabled \
    -Dzstd=disabled -Dxmlconfig=disabled -Dexpat=disabled
ninja -C "${WORK}/mesa" ${JOBS:+-j ${JOBS}} src/freedreno/vulkan/libvulkan_freedreno.so
"${TOOLS}/llvm-strip" --strip-unneeded -o "${PARTS}/arm64-v8a/libspeedynote-turnip.so" \
    "${WORK}/mesa/src/freedreno/vulkan/libvulkan_freedreno.so"

ls -l "${PARTS}/arm64-v8a"
