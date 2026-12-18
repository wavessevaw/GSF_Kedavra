#!/bin/bash
set -eu
cd "$(dirname "$0")/.."
dest=$(realpath -m "$1")
mkdir -p "$dest"
cc -std=c11 -O2 -Iengine predictive/replay.c engine/kfg_vk.c ${LDFLAGS:-} -lm -lvulkan -o "$dest/replay"
