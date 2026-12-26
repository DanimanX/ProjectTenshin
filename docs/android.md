# ProjectTenshin — Android (arm64-v8a, SDL3 + Vulkan)

This guide covers the **Android arm64-v8a** port of **ProjectTenshin**,
modeled on [ProjectGauntlet](https://github.com/DanimanX/ProjectGauntlet)'s
Gradle / SDL3 Android packaging and tailored for *Dead or Alive 3++*'s
AArch64 static recompilation runtime.

## What is included

- **Gradle + Android NDK 27 (`arm64-v8a`) project** under
  `platform/android/` (`org.danimanx.projecttenshin`, `minSdk = 26`,
  `compileSdk = 36`, `targetSdk = 36`).
- **SDL3 3.4.12 (`libSDL3.so`) + Dear ImGui 1.91.9 + SDL3 GPU Vulkan**
  (`recomp_android_vulkan` compiles the full Vulkan presenter, overlay, and
  SDL3 audio backend on every Android CI build).
- **`ProjectTenshinActivity`** (`SDLActivity` subclass): immersive sticky
  fullscreen, display-cutout support, keep-screen-on, and a native Android
  **Storage Access Framework (`ACTION_OPEN_DOCUMENT_TREE`)** disc folder
  importer with progress dialog.
- **Toggleable Xbox / DOA3 touch controller overlay**
  (`platform/android/touch_pad.cpp`): texture-cached 8-way rolling D-pad /
  stick, diamond `X/F`, `Y/P`, `B/K`, `A/T` buttons, `LB`/`RB`/`LT`/`RT`,
  `BACK`/`START`/`MENU` pills, and 2-finger menu toggle.
- **Snapdragon / Adreno optimizations**: Bionic `sched_setaffinity`
  Prime/Gold cluster pinning (`platform/linux/thread_affinity.h`),
  Android `ro.soc.model` / `ro.board.platform` detection and app-cache
  persistent SPIR-V shader cache (`platform/linux/vulkan_freedreno.h`).

## ROM-free release APK vs. local BYOD AOT APK

Zero copyrighted Xbox binaries, game assets, or ROM-derived compiled code
ever enter CI or GitHub Releases.

1. **ROM-free release APK (`ProjectTenshin-*-android-arm64.apk`)**:
   install directly on any Android 8.0+ (`arm64-v8a`) phone, tablet, or
   Snapdragon handheld (Odin 2, Retroid Pocket 5, AYANEO Pocket S, etc.)
   to run the live Vulkan hardware probe, execute the full embedded AArch64
   runtime self-test suite (`fiber_switch_arm64.S`, portable math, D3D8,
   DirectSound, ADPCM, kernel), preview the Xbox/DOA3 touch pad, configure
   settings, and import your DOA3 disc folder via Android SAF.
2. **Personal BYOD AOT APK**: build locally with your own legally obtained
   *Dead or Alive 3* Xbox ISO (Japan 3.1, USA 3.0, or Europe 3.2):

```bash
git submodule update --init tools/xboxrecomp
TENSHIN_DISC=/path/to/doa3.iso platform/android/build_apk.sh
adb install -r dist/ProjectTenshin-1.2.0-android-arm64.apk
```

## Prerequisites for local builds

- JDK 17 (Temurin or OpenJDK)
- Android SDK with `platforms;android-36`, `build-tools;36.0.0`,
  `ndk;27.0.12077973`, `cmake;3.22.1`
- `curl`, `tar`, `python3` (plus `capstone==5.0.7` when using `TENSHIN_DISC`)
