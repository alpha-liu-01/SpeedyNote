#!/bin/bash
# build.sh <folder> : the line finder as a library for the training scripts
cd "$(dirname "$0")" && ${CXX:-g++} -std=c++17 -O3 -ffp-contract=off -Wall -Wextra -Wconversion -Wno-sign-conversion -shared -fPIC -o "${1:-.}/libinklines.so" capi.cpp ../../source/ocr/InkLines.cpp
