# GFG Eclipse 2.0.0 · Sonic

[Русский](#sonic-ru) · [Build](#build) · [Checks](#checks)

This branch contains the GSF Kedavra runtime used by **GFG Eclipse 2.0.0**. For installation, use the matching Decky ZIP from [GFG Extreme releases](https://github.com/wavessevaw/GFG-Extreme/releases). The standalone GSF plugin has its own version numbers and controls.

## Presentation

Gamescope latches game frames and builds the motion history from those inputs alone. At half refresh, the FIFO admission rule starts each window’s next interval from its **actual** last latch. After a delayed frame, this prevents a one-tick catch-up from following a three-tick gap. The scheduler chooses what to show on each display refresh.

| Screen setting | Game cap | Between real frames |
|---|---:|---|
| Steam Deck OLED, 90 Hz | 45 FPS | Hybrid. At steady half refresh the usual presentation offset is one tick, about 11.1 ms. |
| Steam Deck OLED, 80 Hz | 40 FPS | Hybrid. One tick is 12.5 ms. |
| Steam Deck LCD or OLED, 60 Hz | 30 FPS | Interpolation only. A two-tick offset gives the second input time to arrive. |

These offsets describe scheduling. They exclude game simulation, rendering, queuing and display scanout. A cap cannot ensure that the game delivers frames on time.

- **Motion Lock** tries to keep a one- or two-tick offset through a sustained turn. In hybrid mode a late input can leave an empty display slot. The engine can extrapolate briefly when the observed motion supports it. A cut, a reversal or GPU pressure can instead result in a hold.
- **Kedavra Pulse 2.0** uses recent right-stick input to adjust the timing of an observed camera turn in SDR. The late camera adjustment requires a sustained match. It disengages during detected aiming or firing. Controller samples never enter the game through Eclipse.
- **Oracle** checks how well a previous camera model explains a new real SDR image. It stores local confidence and detail estimates on a 16 × 16 grid. **Resonance** uses that evidence to restore a bounded amount of luminance detail on qualifying interpolated surfaces. The centre, strongly mismatched surfaces and HDR bypass this correction.
- **60 Hz** follows a separate schedule. Two display intervals between real frames give a midpoint. Three intervals allow insertions at one third and two thirds. Both use the same measured motion field. Screen-space movement can differ from background camera motion, so disputed SDR boundaries are checked against both directions of flow. There is no extrapolation, Pulse adjustment or third insertion. The offset is about 33.3 ms. Under 20 game FPS, some refreshes must repeat an image. Cuts and sudden recoil can still cause holds or contour errors.

Source map · [FIFO and DRM hooks](hooks.patch) · [scheduler](src/kfg/kfg_forecast.hpp) · [controller](src/kfg/kfg_intent.hpp) · [GPU pass plan](../engine/kfg_predict.h) · [camera validation](../shaders/kfg_stats.comp) · [reconstruction](../shaders/kfg_predict.comp)

## Build

Run from the root of this engine checkout on a Linux build host with Gamescope’s dependencies, native SDL2, libudev development headers, Meson, Ninja, glslang, Python 3 and patchelf. The sample uses a fresh temporary directory because the bundle script replaces its output directory.

```sh
set -eu
work=$(mktemp -d)
git clone https://github.com/ValveSoftware/gamescope "$work/gamescope"
git -C "$work/gamescope" checkout aa289ea5977d8b21b92b0f246f0e8f0c225d180f
git -C "$work/gamescope" submodule update --init
sh kedavra/gamescope/apply.sh "$work/gamescope"
meson setup "$work/build" "$work/gamescope" --prefix=/usr --buildtype=release \
    -Dpipewire=enabled -Denable_openvr_support=false -Denable_tests=false \
    -Denable_gamescope_wsi_layer=false
ninja -C "$work/build" src/gamescope src/gamescopectl
sh kedavra/gamescope/bundle.sh "$work/build" "$work/runtime" kedavra-2.0.0
cat "$work/runtime/VERSION"
```

The runtime identity is `kedavra-2.0.0`. The JSON status field `predictive_version` remains **10** for compatibility. The build host determines compiler output and library versions. When using sdl2-compat, pass a native SDL2 library through `KFG_NATIVE_SDL2`. Additional dependency directories can be supplied through `KFG_LIBRARY_DIRS`. For distribution, include the applicable library notices, licences and corresponding sources. This command sequence builds a runtime and leaves the system installation untouched.

## Checks

From the same checkout, the following commands validate the six Vulkan modules and exercise the 60 Hz schedule and the structure of its GPU pass plan. Shader validation also requires SPIRV-Tools.

```sh
set -eu
out=$(mktemp -d)
bash kedavra/predictive/compile2.sh "$out/spv"
c++ -std=c++17 -O2 -Ikedavra/gamescope/src/kfg -Ikedavra/sched -Ikedavra/engine \
    kedavra/sched/test_interpolation60.cpp -o "$out/check60"
"$out/check60"
python3 kedavra/predictive/test_latch.py
python3 kedavra/predictive/test_motion_decode.py
```

[The shader build script](../predictive/compile2.sh) maps the selection and warp modules to `kfg_velocity.comp` and `kfg_predict.comp`. Each includes a paired path. The source copy in [apply.sh](apply.sh) uses the same mapping. To evaluate physical pacing, use display flips on the device. Offline replay times cannot establish Steam Deck input latency or power draw.

<a id="sonic-ru"></a>
## Sonic на Steam Deck

В этой ветке находится движок для **GFG Eclipse 2.0.0**. Для установки через Decky скачайте ZIP с той же версией из [релизов GFG Extreme](https://github.com/wavessevaw/GFG-Extreme/releases). У отдельного плагина GSF Kedavra своя нумерация версий.

На **OLED при 90 Гц** Eclipse ограничивает игру до 45 FPS. При 80 Гц лимит составляет 40 FPS. Историю движения образуют только реальные кадры игры. Motion Lock старается удерживать постоянную задержку показа при повороте. Если следующий кадр опаздывает и движение остаётся предсказуемым, движок может ненадолго продолжить движение камеры. При смене сцены или перегрузке возможен повтор изображения.

В SDR функция Pulse 2.0 использует свежий ввод правого стика для уточнения момента показа подтверждённого поворота. Oracle проверяет предыдущую модель движения по новому реальному кадру на сетке 16 × 16. На участках с хорошим совпадением Resonance может частично восстановить контраст мелких деталей в промежуточном кадре.

На **LCD и OLED при 60 Гц** лимит равен 30 FPS. Движок ждёт оба реальных кадра. При интервале в два такта он строит середину, при трёх тактах — две вставки на одной и двух третях пути. Прогноз и поправки по стику отключены. Сдвиг показа составляет около 33,3 мс без учёта задержки игры и экрана. Ниже 20 FPS удержания неизбежны. При резкой отдаче возможны ошибки на контуре оружия.

[Команды сборки](#build) и [проверки](#checks) запускаются из корня репозитория. Подготовленный каталог движка остаётся во временной папке. Системные файлы SteamOS эти команды не меняют.
