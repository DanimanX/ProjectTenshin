#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Build ProjectTenshin Android APK (arm64-v8a, SDL3 3.4.12 + Vulkan + DOA3 touch pad).
#
# ROM-free CI / release APK (default):
#   platform/android/build_apk.sh
#
# Local BYOD AOT APK (embeds your legally obtained DOA3 disc's lifted C program):
#   TENSHIN_DISC=/path/to/doa3.iso platform/android/build_apk.sh
set -euo pipefail

HERE="$(cd "$(dirname "$0")" && pwd)"
ROOT="$(cd "$HERE/../.." && pwd)"
VERSION="${TENSHIN_VERSION:-1.3.7}"
VERSION="${VERSION#v}"
VCODE="$(echo "$VERSION" | awk -F. '{printf "%d", $1*10000 + $2*100 + $3}')"
[ "$VCODE" -gt 0 ] || VCODE=10307

SDL3_VER="3.4.12"
SDL3_SHA="f07b958a9ac5020fb7a44cadb957f658b2149c3c8abb4f63145fac9303249db7"
IMGUI_VER="1.91.9"
IMGUI_SHA="3872a5f90df78fced023c1945f4466b654fd74573370b77b17742149763a7a7c"

# Locate JDK 17+
if [ -z "${JAVA_HOME:-}" ] || ! "$JAVA_HOME/bin/java" -version 2>&1 | grep -qE '"(17|21|2[0-9])\.'; then
  for j in /usr/lib/jvm/java-17-openjdk /usr/lib/jvm/java-21-openjdk /usr/lib/jvm/java-17-openjdk-amd64 /usr/lib/jvm/temurin-17-jdk-amd64; do
    if [ -x "$j/bin/java" ]; then
      export JAVA_HOME="$j"
      break
    fi
  done
fi
[ -n "${JAVA_HOME:-}" ] && export PATH="$JAVA_HOME/bin:$PATH"

# Locate Android SDK
if [ -z "${ANDROID_HOME:-}" ] && [ -z "${ANDROID_SDK_ROOT:-}" ]; then
  for s in \
    "$HOME/Android/Sdk" \
    "$HOME/Library/Android/sdk" \
    "/opt/android-sdk" \
    "/usr/local/lib/android/sdk"; do
    if [ -d "$s/platforms" ]; then
      export ANDROID_HOME="$s"
      export ANDROID_SDK_ROOT="$s"
      break
    fi
  done
fi
SDK_DIR="${ANDROID_HOME:-${ANDROID_SDK_ROOT:-}}"
if [ -z "$SDK_DIR" ] || [ ! -d "$SDK_DIR" ]; then
  echo "ERROR: Android SDK not found. Set ANDROID_HOME." >&2
  exit 1
fi
printf 'sdk.dir=%s\n' "$SDK_DIR" > "$HERE/local.properties"

verify_sha256() {
  local expected="$1" file="$2"
  local actual
  if command -v shasum >/dev/null 2>&1; then
    actual="$(shasum -a 256 "$file" | awk '{print $1}')"
  else
    actual="$(sha256sum "$file" | awk '{print $1}')"
  fi
  [ "$actual" = "$expected" ] || { echo "SHA256 mismatch for $file: $actual != $expected" >&2; return 1; }
}

# Fetch & verify pinned SDL3 3.4.12 source
BDIR="$ROOT/build-android"
SDL3_SRC="${TENSHIN_SDL3_SRC:-$BDIR/SDL3-$SDL3_VER}"
if [ ! -f "$SDL3_SRC/CMakeLists.txt" ]; then
  echo "[1/4] Downloading SDL3 $SDL3_VER source..."
  mkdir -p "$BDIR/dl"
  TAR="$BDIR/dl/SDL3-$SDL3_VER.tar.gz"
  curl -fsSL --retry 3 "https://github.com/libsdl-org/SDL/releases/download/release-$SDL3_VER/SDL3-$SDL3_VER.tar.gz" -o "$TAR"
  verify_sha256 "$SDL3_SHA" "$TAR"
  tar -xzf "$TAR" -C "$BDIR"
fi

# Fetch & verify pinned Dear ImGui 1.91.9 source
IMGUI_SRC="${TENSHIN_IMGUI_SRC:-$ROOT/extern/imgui}"
if [ ! -f "$IMGUI_SRC/imgui.cpp" ]; then
  echo "[2/4] Downloading Dear ImGui $IMGUI_VER source..."
  mkdir -p "$BDIR/dl" "$ROOT/extern"
  TAR="$BDIR/dl/imgui-$IMGUI_VER.tar.gz"
  curl -fsSL --retry 3 "https://github.com/ocornut/imgui/archive/refs/tags/v$IMGUI_VER.tar.gz" -o "$TAR"
  verify_sha256 "$IMGUI_SHA" "$TAR"
  tar -xzf "$TAR" -C "$ROOT/extern"
  rm -rf "$ROOT/extern/imgui"
  mv "$ROOT/extern/imgui-$IMGUI_VER" "$ROOT/extern/imgui"
  IMGUI_SRC="$ROOT/extern/imgui"
fi

# Build static libshaderc_combined.a from Android NDK 27 so SDL_GPU Vulkan compiles
# GLSL -> SPIR-V natively on every Android device (no missing libshaderc_shared.so).
NDK_DIR="${ANDROID_NDK_HOME:-$SDK_DIR/ndk/27.0.12077973}"
SHADERC_BUILD="$BDIR/shaderc-arm64"
SHADERC_LIB="$SHADERC_BUILD/obj/local/arm64-v8a/libshaderc_combined.a"
if [ ! -f "$SHADERC_LIB" ] && [ -x "$NDK_DIR/ndk-build" ] && [ -f "$NDK_DIR/sources/third_party/shaderc/Android.mk" ]; then
  echo "[2b/4] Building static NDK shaderc (libshaderc_combined.a) for arm64-v8a..."
  mkdir -p "$SHADERC_BUILD"
  cat > "$SHADERC_BUILD/Application.mk" <<'EOF'
APP_ABI := arm64-v8a
APP_PLATFORM := android-26
APP_STL := c++_shared
APP_OPTIM := release
EOF
  JOBS="$(nproc 2>/dev/null || sysctl -n hw.ncpu 2>/dev/null || echo 4)"
  "$NDK_DIR/ndk-build" -j"$JOBS" \
    NDK_PROJECT_PATH="$SHADERC_BUILD" \
    APP_BUILD_SCRIPT="$NDK_DIR/sources/third_party/shaderc/Android.mk" \
    NDK_APPLICATION_MK="$SHADERC_BUILD/Application.mk" \
    NDK_OUT="$SHADERC_BUILD/obj" \
    NDK_LIBS_OUT="$SHADERC_BUILD/libs" \
    libshaderc_combined
fi

# Copy launcher backdrop into APK assets (not tracked separately in git)
mkdir -p "$HERE/app/src/main/assets"
cp "$ROOT/tools/launcher-background.png" "$HERE/app/src/main/assets/launcher-background.png"

GRADLE_ARGS=(
  "-PtenshinVersionName=$VERSION"
  "-PtenshinVersionCode=$VCODE"
  "-PtenshinSdl3Src=$SDL3_SRC"
  "-PtenshinImGuiSrc=$IMGUI_SRC"
)
if [ -f "$SHADERC_LIB" ]; then
  GRADLE_ARGS+=("-PtenshinShadercLib=$SHADERC_LIB")
fi

# Optional local BYOD AOT lifting when TENSHIN_DISC is supplied
if [ -n "${TENSHIN_DISC:-}" ]; then
  echo "[3/4] Lifting legal DOA3 disc ($TENSHIN_DISC) for Android arm64-v8a AOT APK..."
  if [ ! -d "$ROOT/tools/xboxrecomp/tools" ]; then
    git -C "$ROOT" submodule update --init tools/xboxrecomp
  fi
  PYTHON="python3"
  [ -x "$ROOT/private/venv/bin/python3" ] && PYTHON="$ROOT/private/venv/bin/python3"
  META_FILE="$BDIR/aot_meta.env"
  rm -f "$META_FILE"
  "$PYTHON" - "$ROOT" "$TENSHIN_DISC" "$META_FILE" <<'PYEOF'
import gzip, sys, uuid
from pathlib import Path

root = Path(sys.argv[1]).resolve()
src = Path(sys.argv[2]).resolve()
meta_file = Path(sys.argv[3])
sys.path.insert(0, str(root / "tools"))
import build_game

disc = build_game.find_disc(src, movies=False)
xbe, version = build_game.disc_version(disc)
work = root / "private" / ("android-program-" + uuid.uuid4().hex[:8])
work.mkdir(parents=True)
generated = work / "generated"
recipe = root / "tools" / version["recipe"]
functions = work / "functions.json"
functions.write_bytes(gzip.decompress((recipe / "functions.json.gz").read_bytes()))

build_game.run_logged([
    sys.executable, "-u", "-m", "tools.recomp", xbe, "--all", "--split", "1000",
    "--game-name", "Dead or Alive 3",
    "--functions", functions, "--disasm-dir", work / "none",
    "--func-id-dir", work / "none", "--abi-dir", work / "none",
    "--icall-sites", work / "none.json",
    "--manual-functions", recipe / "manual_functions.json",
    "--exclude-manual", root / "recomp-runtime" / version["forwards"],
    "--gen-dir", generated, "--output-dir", work / "metadata",
], work / "lift.log", build_game.LIFTER)

build_game.use_windows_newlines(generated)
manifest, ebp = build_game.program_manifest(generated)
if (manifest, ebp) != (version["program"], version["ebp"]):
    raise ValueError(f"Generated program {manifest} differs from validated {version['program']}")

meta_file.write_text(
    f"PROG_DIR='{generated.as_posix()}'\n"
    f"PROG_MANIFEST='{manifest}'\n"
    f"PROG_EBP='{ebp}'\n"
    f"PROG_JP='{'ON' if version['jp'] else 'OFF'}'\n"
    f"PROG_EUR='{'ON' if version['eur'] else 'OFF'}'\n",
    encoding="utf-8",
)
PYEOF
  # shellcheck disable=SC1090
  source "$META_FILE"
  GRADLE_ARGS+=(
    "-PtenshinProgramDir=$PROG_DIR"
    "-PtenshinProgramManifest=$PROG_MANIFEST"
    "-PtenshinProgramEbp=$PROG_EBP"
    "-PtenshinDoa3Jp=$PROG_JP"
    "-PtenshinDoa3Eur=$PROG_EUR"
  )
else
  echo "[3/4] Building ROM-free Android arm64-v8a APK v$VERSION (Vulkan probe + AArch64 runtime + touch pad)..."
fi

cd "$HERE"
./gradlew assembleRelease "${GRADLE_ARGS[@]}"

APK_IN="$HERE/app/build/outputs/apk/release/app-release.apk"
mkdir -p "$ROOT/dist"
APK_OUT="$ROOT/dist/ProjectTenshin-${VERSION}-android-arm64.apk"
cp "$APK_IN" "$APK_OUT"

echo "[4/4] Built signed Android APK:"
ls -lh "$APK_OUT"
