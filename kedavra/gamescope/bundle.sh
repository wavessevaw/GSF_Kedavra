#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later
#
# Bundles a built KEDAVRA Gamescope with the shared libraries it was linked against,
# so it runs on SteamOS whose libraries are older than the build host's:
#   bundle.sh <gamescope build dir> <out dir> <version string>
# Traverse DT_NEEDED from both executables and stop at SteamOS driver and
# daemon boundaries. The native SDL2 provider can be selected explicitly
# with KFG_NATIVE_SDL2 when the build system uses sdl2-compat.
set -eu
BUILD=${1:?build dir}
OUT=${2:?out dir}
VERSION=${3:?version}
PREFIX=/var/lib/kedavra/runtime
LOADER=ld-linux-x86-64.so.2

GLIBC='^(ld-linux.*|libc|libm|libmvec|libdl|libpthread|librt|libresolv|libutil|libanl|libBrokenLocale|libnss_.*|libthread_db)\.so'

rm -rf "$OUT"
mkdir -p "$OUT/bin" "$OUT/lib"
cp "$BUILD/src/gamescope" "$BUILD/src/gamescopectl" "$OUT/bin/"
python3 "$(dirname "$0")/runtime_libs.py" "$BUILD" "$OUT"
[ -f "$OUT/lib/$LOADER" ] || { echo "no $LOADER in the ldd closure" >&2; exit 1; }
for f in "$OUT"/bin/* "$OUT"/lib/*; do
	if basename "$f" | grep -Eq "$GLIBC"; then
		continue
	fi
	patchelf --set-rpath "$PREFIX/lib" "$f"
done
for b in "$OUT"/bin/*; do
	patchelf --set-interpreter "$PREFIX/lib/$LOADER" "$b"
done
chmod 755 "$OUT" "$OUT/bin" "$OUT/lib" "$OUT/bin/"* "$OUT/lib/$LOADER"
echo "$VERSION" > "$OUT/VERSION"
ls "$OUT/lib" > "$OUT/LIBS"
du -sh "$OUT"
