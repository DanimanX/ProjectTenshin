ProjectTenshin — Dead or Alive 3++ for Nintendo Switch (.nro)
=============================================================

Powered by Turbo Switch Vulkan (Mesa 26.2.3 NVK, kkozhelin/turbo-switch-vulkan)
over libnx NWindow (VK_NN_vi_surface) on Tegra X1 GM20B, with devkitA64 AArch64
cooperative fiber switching (fiber_switch_arm64.S) and Joy-Con / Pro Controller
support.

Bring Your Own Data (BYOD)
--------------------------
ProjectTenshin does NOT include Dead or Alive 3 or any copyrighted Xbox game
files or ROM-derived code.

Installation (Atmosphere / Homebrew Menu)
-----------------------------------------
1. Copy the `switch/ProjectTenshin/` folder onto your SD card so you have:
     sdmc:/switch/ProjectTenshin/ProjectTenshin.nro
2. Copy your legally obtained extracted Dead or Alive 3 Xbox disc into:
     sdmc:/switch/ProjectTenshin/disc/
3. Launch ProjectTenshin via **Title Takeover (hold R while launching a game)**
   for full RAM access — required for Turbo Switch Vulkan (Mesa NVK).
   Applet Mode falls back to SDL2 software rendering with reduced RAM.

Controls
--------
  L / R ................ Switch tabs (Diagnostics, Self-Test, Settings, BYOD)
  D-Pad / Left Stick ... Navigate rows
  Left / Right ......... Adjust settings
  A .................... Run AArch64 runtime self-test / rescan disc folder
  + (Plus) / HOME ...... Exit cleanly to Homebrew Menu

What the ROM-free NRO verifies on Switch hardware
-------------------------------------------------
- Tegra X1 GM20B Turbo Switch Vulkan (Mesa 26.2.3 NVK) GPU init & swapchain
- Hardware texture/depth/MSAA probe (BGRA8, DXT1/3/5, D24S8, D32S8, D32F, 2x/4x)
- Full embedded AArch64 static recompilation runtime self-test suite
  (fiber_switch_arm64.S, portable IEEE math, D3D8, DirectSound, ADPCM, Kernel)
- Persistent settings in sdmc:/switch/ProjectTenshin/launcher.json

Credits & Source
----------------
- ProjectTenshin: https://github.com/DanimanX/ProjectTenshin
- Upstream doa3-re: https://github.com/NoRain211/doa3-re
- Turbo Switch Vulkan (MIT): https://github.com/kkozhelin/turbo-switch-vulkan
