#!/bin/sh
# Builds qtcanvaspainter for the aarch64 sysroot (and for the host, so any
# host tools the module needs exist). Runs during the image build.
set -eu

QT_VERSION=${QT_VERSION:-6.12.1}
QT_MINOR=${QT_VERSION%.*}
SRC=qtcanvaspainter-everywhere-src-${QT_VERSION}
URL=https://download.qt.io/official_releases/qt/${QT_MINOR}/${QT_VERSION}/submodules/${SRC}.tar.xz

mkdir -p /opt/src && cd /opt/src
curl -fsSL -o ${SRC}.tar.xz "$URL"
tar xf ${SRC}.tar.xz

# Host build, installed into the image's own /usr (beside the host Qt).
cmake -S ${SRC} -B build-host -G Ninja \
    -DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX=/usr \
    -DQT_BUILD_EXAMPLES=OFF -DQT_BUILD_TESTS=OFF
cmake --build build-host
cmake --install build-host

# Target build, installed into the sysroot's /usr.
cmake -S ${SRC} -B build-aarch64 -G Ninja \
    -DCMAKE_TOOLCHAIN_FILE=/opt/cross/aarch64-alpine.cmake \
    -DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX=/usr \
    -DCMAKE_STAGING_PREFIX=/sysroot/usr \
    -DQT_BUILD_EXAMPLES=OFF -DQT_BUILD_TESTS=OFF
cmake --build build-aarch64
cmake --install build-aarch64

rm -rf /opt/src
