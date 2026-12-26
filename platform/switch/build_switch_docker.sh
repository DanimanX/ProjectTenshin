#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Local Docker wrapper to build ProjectTenshin for Nintendo Switch (.nro)
# using devkitpro/devkita64 + kkozhelin/turbo-switch-vulkan (Mesa 26.2.3 NVK).
#
# Usage:
#   ./platform/switch/build_switch_docker.sh [OUT_DIR]
set -euo pipefail
REPO="$(cd "$(dirname "$0")/../.." && pwd)"
OUT="${1:-dist}"
ENV_ARGS=()
if [ -n "${TENSHIN_VERSION:-}" ]; then
  ENV_ARGS+=(-e "TENSHIN_VERSION=$TENSHIN_VERSION")
fi
docker run --rm --user "$(id -u):$(id -g)" \
  -v "$REPO:/w" -w /w \
  "${ENV_ARGS[@]}" \
  devkitpro/devkita64:latest \
  bash -lc "platform/switch/make_nro.sh '$OUT'"
