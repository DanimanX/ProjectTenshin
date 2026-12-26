#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# ProjectTenshin — BYOD AOT Game Builder for Android arm64-v8a + Vulkan.
#
# Lifts your own legally obtained Dead or Alive 3 ISO / extracted disc folder
# (Japan 3.1, USA 3.0, or Europe 3.2) via tools/xboxrecomp into native C code
# (recomp_0000.c..recomp_XXXX.c) and compiles a 100% native AOT ARM64 Vulkan
# Android APK with statically linked NDK shaderc and on-screen DOA3 touch pad.
#
# Usage:
#   tools/build-android-game.sh /path/to/doa3.iso
#   tools/build-android-game.sh /path/to/extracted-disc-folder
set -euo pipefail
cd "$(dirname "$0")/.."

if [ "$#" -lt 1 ]; then
    echo "Usage: $0 <doa3.iso | extracted-disc-dir>" >&2
    exit 1
fi

export TENSHIN_DISC="$1"
echo "[ProjectTenshin] Building native AOT Android arm64-v8a Vulkan APK from: $TENSHIN_DISC"
exec platform/android/build_apk.sh
