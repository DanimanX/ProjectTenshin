#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Nintendo Switch (.nro) package of ProjectTenshin using devkitA64 + Turbo Switch Vulkan
# (https://github.com/kkozhelin/turbo-switch-vulkan, Mesa 26.2.3 NVK static libvulkan.a).
#
# Run inside the devkitpro/devkita64 container (or any host with $DEVKITPRO/cmake/Switch.cmake):
#   platform/switch/make_nro.sh [OUT_DIR]
#
# Optional env vars:
#   TENSHIN_VERSION    Package version (default: 1.2.0)
#   TURBO_VK_VERSION   Turbo Switch Vulkan release tag (default: v2.0)
#   TURBO_VK_DIR       Pre-extracted turbo-switch-vulkan dir (skips download)
#   VULKAN_HEADERS_DIR Pre-extracted Vulkan-Headers include/ dir (skips download)
#   JOBS               Parallel ninja jobs (default: nproc)
set -euo pipefail

HERE="$(cd "$(dirname "$0")" && pwd)"
ROOT="$(cd "$HERE/../.." && pwd)"
OUT="$(mkdir -p "${1:-dist}" && cd "${1:-dist}" && pwd)"
VERSION="${TENSHIN_VERSION:-1.3.3}"
VERSION="${VERSION#v}"

DEVKITPRO="${DEVKITPRO:-/opt/devkitpro}"
TOOLCHAIN="$DEVKITPRO/cmake/Switch.cmake"
if [ ! -f "$TOOLCHAIN" ]; then
  echo "ERROR: $TOOLCHAIN not found. Run inside devkitpro/devkita64 or install devkitA64." >&2
  exit 1
fi

B="$ROOT/build-switch"
DEPS="$B/deps"
mkdir -p "$DEPS"

# 1. Fetch Turbo Switch Vulkan (kkozhelin/turbo-switch-vulkan)
TURBO_VK_VERSION="${TURBO_VK_VERSION:-v2.0}"
TURBO_VK_DIR="${TURBO_VK_DIR:-$DEPS/turbo-switch-vulkan-${TURBO_VK_VERSION}}"
if [ ! -f "$TURBO_VK_DIR/lib/libvulkan.a" ] || [ ! -f "$TURBO_VK_DIR/stubs/switch_elf_stubs.c" ]; then
  echo "[1/4] Downloading Turbo Switch Vulkan ${TURBO_VK_VERSION}..."
  mkdir -p "$TURBO_VK_DIR"
  ZIP="$DEPS/turbo-switch-vulkan-${TURBO_VK_VERSION}-standard.zip"
  curl -fSL --retry 3 "https://github.com/kkozhelin/turbo-switch-vulkan/releases/download/${TURBO_VK_VERSION}/turbo-switch-vulkan-${TURBO_VK_VERSION}-standard.zip" -o "$ZIP"
  if command -v unzip >/dev/null 2>&1; then
    unzip -qo "$ZIP" -d "$TURBO_VK_DIR"
  else
    python3 -c "import zipfile; zipfile.ZipFile('$ZIP').extractall('$TURBO_VK_DIR')"
  fi
fi

# 2. Fetch Khronos Vulkan-Headers (for <vulkan/vulkan.h> + <vulkan/vulkan_vi.h>)
VULKAN_HEADERS_VER="${VULKAN_HEADERS_VER:-v1.4.304}"
VULKAN_HEADERS_DIR="${VULKAN_HEADERS_DIR:-$DEPS/Vulkan-Headers-${VULKAN_HEADERS_VER#v}/include}"
if [ ! -f "$VULKAN_HEADERS_DIR/vulkan/vulkan.h" ]; then
  echo "[2/4] Downloading Khronos Vulkan-Headers ${VULKAN_HEADERS_VER}..."
  TGZ="$DEPS/vulkan-headers-${VULKAN_HEADERS_VER}.tar.gz"
  curl -fSL --retry 3 "https://github.com/KhronosGroup/Vulkan-Headers/archive/refs/tags/${VULKAN_HEADERS_VER}.tar.gz" -o "$TGZ"
  tar -xzf "$TGZ" -C "$DEPS"
fi

# 3. Configure & build Switch ELF with devkitA64 + Turbo Switch Vulkan
echo "[3/4] Building ProjectTenshin for Nintendo Switch (devkitA64 + Turbo Switch Vulkan)..."
JOBS="${JOBS:-$(nproc 2>/dev/null || echo 4)}"

CMAKE_EXTRA=()
if [ -n "${RECOMP_PROGRAM_DIR:-}" ] && [ -n "${RECOMP_PROGRAM_MANIFEST_SHA256:-}" ]; then
  echo "  -> BYOD AOT mode enabled (RECOMP_PROGRAM_DIR=${RECOMP_PROGRAM_DIR})"
  CMAKE_EXTRA+=(
    "-DRECOMP_PROGRAM_DIR=$ROOT/${RECOMP_PROGRAM_DIR}"
    "-DRECOMP_PROGRAM_MANIFEST_SHA256=${RECOMP_PROGRAM_MANIFEST_SHA256}"
    "-DRECOMP_PROGRAM_EBP_EXPECTED=${RECOMP_PROGRAM_EBP_EXPECTED:-0}"
    "-DRECOMP_DOA3_JP=${RECOMP_DOA3_JP:-OFF}"
    "-DRECOMP_DOA3_EUR=${RECOMP_DOA3_EUR:-OFF}"
    "-DRECOMP_NETPLAY_VERSION=switch-${VERSION}"
  )
fi

cmake -S "$ROOT/recomp-runtime" -B "$B" -G Ninja \
  -DCMAKE_TOOLCHAIN_FILE="$TOOLCHAIN" \
  -DCMAKE_BUILD_TYPE=Release \
  -DRECOMP_APP_VERSION="$VERSION" \
  -DRECOMP_SWITCH_VULKAN=ON \
  -DRECOMP_TURBO_VULKAN_DIR="$TURBO_VK_DIR" \
  -DRECOMP_VULKAN_HEADERS_DIR="$VULKAN_HEADERS_DIR" \
  -DCMAKE_C_FLAGS_RELEASE="-O2 -DNDEBUG" \
  -DCMAKE_CXX_FLAGS_RELEASE="-O2 -DNDEBUG" \
  "${CMAKE_EXTRA[@]}"

cmake --build "$B" --target projecttenshin_switch -j"$JOBS"

ELF="$B/projecttenshin_switch.elf"
[ -f "$ELF" ] || ELF="$B/projecttenshin_switch"
if [ ! -f "$ELF" ]; then
  echo "ERROR: built Switch ELF not found in $B" >&2
  exit 1
fi

echo "Verifying Turbo Switch Vulkan and AArch64 fiber symbols in ELF:"
"$DEVKITPRO/devkitA64/bin/aarch64-none-elf-nm" "$ELF" \
  | grep -E "vkCreateViSurfaceNN|recomp_fiber_switch|nvk_" | head -n 15 || true

# 4. Package NACP + Icon + NRO + ZIP
echo "[4/4] Creating ProjectTenshin.nro and Switch release zip..."
NACP="$B/ProjectTenshin.nacp"
"$DEVKITPRO/tools/bin/nacptool" --create "ProjectTenshin" "DanimanX" "$VERSION" "$NACP"

ICON="$DEVKITPRO/libnx/default_icon.jpg"
if [ -f "$ROOT/assets/icon/icon.png" ] && command -v python3 >/dev/null 2>&1; then
  if python3 -c "from PIL import Image; im=Image.open('$ROOT/assets/icon/icon.png').convert('RGB').resize((256,256)); im.save('$B/icon.jpg','JPEG',quality=92)" 2>/dev/null; then
    ICON="$B/icon.jpg"
  fi
fi

STRIPPED="$B/projecttenshin_switch.stripped.elf"
cp "$ELF" "$STRIPPED"
"$DEVKITPRO/devkitA64/bin/aarch64-none-elf-strip" --strip-all "$STRIPPED"

P="$B/pkg"
rm -rf "$P"
mkdir -p "$P/switch/ProjectTenshin/disc" "$P/switch/ProjectTenshin/saves" "$P/switch/ProjectTenshin/licenses"
"$DEVKITPRO/tools/bin/elf2nro" "$STRIPPED" "$P/switch/ProjectTenshin/ProjectTenshin.nro" \
  --nacp="$NACP" \
  --icon="$ICON"

cp "$HERE/README.txt" "$P/switch/ProjectTenshin/README.txt"
cp "$ROOT/LICENSE" "$P/switch/ProjectTenshin/licenses/ProjectTenshin-GPL3.txt"
cp "$ROOT/NOTICE" "$P/switch/ProjectTenshin/licenses/NOTICE.txt"
cp "$TURBO_VK_DIR/THIRD_PARTY_NOTICES.md" "$P/switch/ProjectTenshin/licenses/TURBO_VULKAN_NOTICES.md" 2>/dev/null || true
printf 'Place your legal extracted Dead or Alive 3 Xbox disc (default.xbe + data) here.\n' \
  > "$P/switch/ProjectTenshin/disc/PUT_YOUR_DISC_HERE.txt"

ZIP_OUT="$OUT/ProjectTenshin-${VERSION}-switch.zip"
rm -f "$ZIP_OUT"
(cd "$P" && if command -v zip >/dev/null 2>&1; then zip -qr "$ZIP_OUT" switch;
            else python3 -c "import shutil; shutil.make_archive('$OUT/ProjectTenshin-${VERSION}-switch', 'zip', '.', 'switch')"; fi)

ls -lh "$P/switch/ProjectTenshin/ProjectTenshin.nro" "$ZIP_OUT"
echo "$ZIP_OUT"
