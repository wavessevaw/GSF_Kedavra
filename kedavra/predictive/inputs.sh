#!/bin/bash
set -euo pipefail
dir=$(realpath "$1")
mkdir -p "$dir"/input
for f in "$2" "$3"; do
  i=$((${i:-0}+1))
  ffmpeg -threads 2 -v error -y -i "$f" -vf "select='between(n,68,92)'" -fps_mode passthrough -pix_fmt rgba -f rawvideo "$dir/input/game$i.raw"
done
for s in fast_pan objects_hud occlusion reverse thin_lines static scene_cut rotation particles h_turn64 grain_turn dolly; do
  "$dir/replay" render "$s" >"$dir/input/$s.raw"
  echo "$s"
done
