#!/bin/sh
set -eu
dest=$(realpath -m "$1")
mkdir -p "$dest"
cd "$(dirname "$0")"
# No libvulkan dependency. All Vulkan entry points are dispatched down-chain.
"${CXX:-c++}" -std=c++17 -O2 -Wall -Wextra -Wno-missing-field-initializers -Werror -fPIC -fvisibility=hidden -fvisibility-inlines-hidden -pthread -shared -Wl,--exclude-libs,ALL,-z,defs,-z,now,-z,relro -o "$dest/libGFGDirect.so" layer.cpp
strip --strip-unneeded "$dest/libGFGDirect.so"
cp VK_LAYER_GFG_direct.json run "$dest/"
