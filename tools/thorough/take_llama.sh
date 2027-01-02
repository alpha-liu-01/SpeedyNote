#!/bin/bash
# take_llama.sh <folder with llama.cpp> [name of its version] : takes what SpeedyNote needs of it into thirdparty/llama.
# CMakeLists.txt, README.md and left-out-*.cpp there are ours and stay.
set -e
src=$(realpath "$1"); cd "$(dirname "$0")/../.."; to=thirdparty/llama
[ -f "$src/src/llama.cpp" ] || { echo "This isn't llama.cpp: $src"; exit 1; }
mkdir -p $to
take() { rsync -a --delete --prune-empty-dirs "$@"; }
take --include='/CMakeLists.txt' --include='/cmake/***' --include='/include/***' --include='/src/' --include='/src/*.*' \
     --include='/src/ggml-cpu/***' --include='/src/ggml-vulkan/***' --include='/src/ggml-metal/***' --exclude='*' "$src/ggml/" $to/ggml/
take "$src/include/" $to/include/
take "$src/src/" $to/src/
take --include='/mtmd*.h' --exclude='/mtmd-cli.cpp' --exclude='/mtmd-helper*' --include='/mtmd*.cpp' --include='/models/***' --include='/debug/***' \
     --exclude='*' "$src/tools/mtmd/" $to/mtmd/
cp "$src/LICENSE" $to/LICENSE.txt
patch -p1 < tools/thorough/windows-arm.patch   # variants for the processors of Windows on ARM
python3 -B tools/thorough/trim_llama.py $to     # without the other networks
[ -z "$2" ] || echo "$2" > $to/VERSION
du -sh $to
