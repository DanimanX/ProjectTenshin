ProjectTenshin — Dead or Alive 3++ for Android (arm64-v8a, SDL3 + Vulkan)
=========================================================================

Native Android arm64-v8a port of ProjectTenshin (based on NoRain211/doa3-re)
built with Android NDK 27, SDL3 3.4.12, Dear ImGui 1.91.9, SDL3 GPU Vulkan,
Snapdragon Prime/Gold CPU cluster affinity, persistent SPIR-V shader cache,
toggleable Xbox / DOA3 touch controls, and Android SAF disc folder importing.

Bring Your Own Data (BYOD)
--------------------------
CI/release APKs contain ZERO copyrighted Xbox binaries, game assets, or
ROM-derived compiled code.

What the release APK includes:
  - Live Snapdragon / Adreno Vulkan hardware probe (BGRA8, DXT1/3/5, A8,
    D24S8 UBWC/LRZ, D32S8, D32F, MSAA 2x/4x, shaderc check, CPU clusters)
  - Embedded AArch64 static recompilation runtime self-test suite
    (fiber_switch_arm64.S cooperative fibers, portable math, D3D8, DirectSound,
    Xbox ADPCM, kernel memory/threads/crypto/RTL)
  - Interactive Xbox / DOA3 touch controller overlay preview
  - Persistent settings editor (scale, MSAA, aspect ratio, Adreno depth,
    simple water, volume, touch pad toggle, Prime/Gold core pinning)
  - Native Android SAF folder importer for your extracted DOA3 disc

Building your personal AOT Android APK (with your own legal DOA3 ISO)
---------------------------------------------------------------------
On Linux or macOS with JDK 17 and Android SDK (API 36, NDK 27.0.12077973,
CMake 3.22.1):

  git submodule update --init tools/xboxrecomp
  TENSHIN_DISC=/path/to/doa3.iso platform/android/build_apk.sh

This lifts your legal DOA3 ISO (Japan 3.1, USA 3.0, or Europe 3.2) and compiles
the full native Dead or Alive 3++ AOT runner directly into:
  dist/ProjectTenshin-1.2.0-android-arm64.apk

Install via adb:
  adb install -r dist/ProjectTenshin-1.2.0-android-arm64.apk
