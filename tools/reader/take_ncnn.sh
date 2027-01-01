#!/bin/bash
# take_ncnn.sh <folder with the sources of ncnn> <folder with builds> : makes thirdparty/ncnn again
#
# Only the files that a build for one of our systems has used are taken. So first build it from the whole sources, with
# our options.cmake in them, for x86 and ARM, 64 and 32 bit, once each:
#   cp thirdparty/ncnn/options.cmake <sources>/
#   cmake -S tools/reader/ncnn -B <builds>/x86 -DNCNN_DIR=<sources> -DCMAKE_BUILD_TYPE=Release && cmake --build <builds>/x86
set -e
FROM=$(realpath "$1") BUILDS=$(realpath "$2"); cd "$(dirname "$0")/../../thirdparty/ncnn"
# (these only for Apple's compiler, and for Windows on ARM)
MORE="src/ruapu.h src/layer/arm/neon_mathfun_fp16s.h"
LIST=$(mktemp); NAME=$(basename "$FROM")
{ find -L "$BUILDS" -name "*.d" -exec cat {} + | tr ' \\' '\n\n' | grep -oE "/$NAME/(src|cmake)/[^ ]*" | sed "s|^/$NAME/||"
  cd "$FROM"; ls $MORE LICENSE.txt CMakeLists.txt src/CMakeLists.txt src/*.in src/layer_type.h src/layer_shader_type.h cmake/*.cmake cmake/*.in; } | sort -u > "$LIST"
rsync -a --files-from="$LIST" "$FROM/" ./
echo "$(wc -l < "$LIST") files"
