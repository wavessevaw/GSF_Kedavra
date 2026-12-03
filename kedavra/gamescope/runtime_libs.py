"""Stage the ELF dependency graph up to SteamOS-owned loader/driver boundaries."""
import os
import re
import shutil
import subprocess
import sys
from pathlib import Path

SYSTEM = re.compile(r"lib(?:vulkan|gbm|EGL|GLESv[12]|GL|GLX|GLdispatch|OpenGL|drm_amdgpu|drm_radeon|udev|systemd|asound|pulse(?:simple|-simple)?|pulsecommon-[\d.]+|pipewire-0\.3|dbus-1)\.so")
def stage(dest, dirs):
    libs = dest / "lib"
    pending = list((dest / "bin").iterdir())
    seen = set()
    overrides = {}
    if os.getenv("KFG_NATIVE_SDL2"):
        overrides["libSDL2-2.0.so.0"] = Path(os.environ["KFG_NATIVE_SDL2"])
    while pending:
        binary = pending.pop()
        info = subprocess.check_output(["readelf", "-Wd", binary], text=True)
        for name in re.findall(r"\(NEEDED\).*?\[([^]]+)\]", info) + ["ld-linux-x86-64.so.2"]:
            if SYSTEM.match(name) or name in seen:
                continue
            seen.add(name)
            source = overrides.get(name) or next((d/name for d in dirs if (d/name).is_file()), None)
            if source is None:
                raise RuntimeError(f"{binary.name} requires {name}; supply its build library directory")
            if name == "libSDL2-2.0.so.0" and b"Failed loading SDL3 library" in source.read_bytes():
                raise RuntimeError("Set KFG_NATIVE_SDL2 to native SDL2 (validated with 2.32.4)")
            shutil.copyfile(source, libs/name)
            pending.append(libs/name)
    if "libSDL3.so.0" in seen:
        raise RuntimeError("Unexpected SDL3 dependency")

if __name__ == "__main__":
    build, dest = map(Path, sys.argv[1:3])
    paths = [Path(p) for p in os.environ.get("KFG_LIBRARY_DIRS","").split(os.pathsep) if p]
    paths += [build/"subprojects/libliftoff"]
    paths += [Path(p) for p in ("/usr/lib/x86_64-linux-gnu","/lib/x86_64-linux-gnu","/usr/lib","/lib64")]
    stage(dest, paths)
