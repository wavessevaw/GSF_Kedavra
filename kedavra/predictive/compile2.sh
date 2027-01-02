#!/bin/bash
set -eu
dest=$(realpath -m "$1")
mkdir -p "$dest"
cd "$(dirname "$0")/.."
for s in reduce me stats select warp copy post smaa_edge smaa_weight smaa_blend sr_inverse sr_merge sep6;do
    src=$s
    case "$s" in select) src=velocity;; warp) src=predict;; esac
    glslangValidator -V "shaders/kfg_$src.comp" -o "$dest/kfg_$s.spv"
    spirv-val --target-env vulkan1.3 --scalar-block-layout "$dest/kfg_$s.spv"
done
