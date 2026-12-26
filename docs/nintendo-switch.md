# ProjectTenshin — Nintendo Switch (.nro, devkitA64 + Turbo Switch Vulkan)

This guide covers the **Nintendo Switch (`.nro`)** port of **ProjectTenshin**,
powered by **devkitA64 + libnx** and **Turbo Switch Vulkan**
([kkozhelin/turbo-switch-vulkan](https://github.com/kkozhelin/turbo-switch-vulkan),
Mesa 26.2.3 NVK static `libvulkan.a` over `VK_NN_vi_surface`), following the
same packaging pipeline proven in
[ProjectGauntlet](https://github.com/DanimanX/ProjectGauntlet).

## What is included

- **Turbo Switch Vulkan presenter & hardware probe**
  (`platform/switch/switch_vk.cpp`): initializes Mesa 26.2.3 NVK on Tegra X1
  GM20B via `nwindowGetDefault()` and `vkCreateViSurfaceNN`, probes hardware
  texture/depth/MSAA support (`BGRA8`, `DXT1/3/5`, `D24S8`, `D32S8`, `D32F`,
  MSAA 2×/4×), and presents triple-buffered frames via `vkCmdBlitImage`.
  Falls back gracefully to `switch-sdl2` when launched in Applet Mode.
- **Native AArch64 runtime & fiber switcher**: compiles `recomp-runtime`
  including `fiber_switch_arm64.S`, page-aligned libnx fiber stacks, portable
  math, D3D8/DirectSound/ADPCM models, and Switch SDMC filesystem compatibility
  in `win32_compat.c` and `save_transaction.cpp`.
- **Switch `.nro` packaging** (`platform/switch/make_nro.sh`): builds inside
  `devkitpro/devkita64:latest`, strips the ELF, attaches NACP metadata and the
  256×256 JPEG ProjectTenshin icon, and produces
  `dist/ProjectTenshin-<version>-switch.zip`.

## Installation on Nintendo Switch (Atmosphere)

1. Extract `ProjectTenshin-<version>-switch.zip` onto the root of your SD card
   so you have:
   ```text
   sdmc:/switch/ProjectTenshin/ProjectTenshin.nro
   sdmc:/switch/ProjectTenshin/disc/
   sdmc:/switch/ProjectTenshin/saves/
   ```
2. Launch via **Title Takeover** (**hold R while launching any installed game**)
   so the homebrew receives full RAM access required by Mesa NVK Vulkan.
   Do not expect full Vulkan memory headroom in Applet Mode.

## Building locally with Docker

```bash
./platform/switch/build_switch_docker.sh dist
```

This pulls `devkitpro/devkita64:latest`, fetches Turbo Switch Vulkan `v2.0`
and Khronos `Vulkan-Headers v1.4.304`, builds `projecttenshin_switch.elf`,
verifies `vkCreateViSurfaceNN` and `recomp_fiber_switch` symbols, and writes
`dist/ProjectTenshin-1.2.0-switch.zip`.
