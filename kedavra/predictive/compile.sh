#!/bin/bash
set -eu
cd "$(dirname "$0")/.."
dest=$(realpath -m "$1")
for m in stable camera local predict consensus hybrid;do
    mkdir -p "$dest/$m"
    case "$m" in stable) n=0;; camera) n=1;; local) n=2;; predict) n=3;; consensus) n=4;; hybrid) n=5;; esac
    for s in reduce me stats select warp;do
        src=$s
        if [ "$n" != 0 ];then
            case "$s" in select) src=velocity;; warp) src=predict;; esac
        fi
        out="$dest/$m/kfg_$s.spv"
        glslangValidator -V -DPREDICT_METHOD=$n "shaders/kfg_$src.comp" -o "$out"
        spirv-val --target-env vulkan1.3 --scalar-block-layout "$out"
    done
done
