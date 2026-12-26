#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# ProjectTenshin — BYOD AOT Game Builder for Nintendo Switch (.nro) + Turbo Switch Vulkan.
#
# Lifts your own legally obtained Dead or Alive 3 ISO / extracted disc folder
# (Japan 3.1, USA 3.0, or Europe 3.2) via tools/xboxrecomp into native C code
# (recomp_0000.c..recomp_XXXX.c) and cross-compiles a 100% native AOT AArch64
# Nintendo Switch .nro powered by devkitA64 + Turbo Switch Vulkan (Mesa 26.2.3 NVK).
#
# Usage:
#   tools/build-switch-game.sh /path/to/doa3.iso
#   tools/build-switch-game.sh /path/to/extracted-disc-folder
set -euo pipefail
cd "$(dirname "$0")/.."

if [ "$#" -lt 1 ]; then
    echo "Usage: $0 <doa3.iso | extracted-disc-dir>" >&2
    exit 1
fi

DISC_SRC="$1"
ROOT="$PWD"

if [ ! -d "tools/xboxrecomp/tools" ]; then
    echo "[ProjectTenshin] Initializing tools/xboxrecomp submodule..."
    git submodule update --init tools/xboxrecomp
fi

VENV="$ROOT/private/venv"
PYTHON="python3"
if [ ! -f "$VENV/bin/python3" ]; then
    python3 -m venv "$VENV" >/dev/null 2>&1 || rm -rf "$VENV"
fi
[ -f "$VENV/bin/python3" ] && PYTHON="$VENV/bin/python3"
"$PYTHON" -c "import capstone; assert capstone.__version__ == '5.0.7'" 2>/dev/null || \
    "$PYTHON" -m pip install --quiet capstone==5.0.7

echo "[ProjectTenshin] Lifting Dead or Alive 3 disc ($DISC_SRC) for Nintendo Switch AOT..."
META_FILE="$ROOT/private/switch_aot_meta.env"
rm -f "$META_FILE"
"$PYTHON" - "$ROOT" "$DISC_SRC" "$META_FILE" <<'PYEOF'
import gzip, sys, uuid
from pathlib import Path

root = Path(sys.argv[1]).resolve()
src = Path(sys.argv[2]).resolve()
meta_file = Path(sys.argv[3]).resolve()
sys.path.insert(0, str(root / "tools"))
import build_game

disc = build_game.find_disc(src, movies=False)
xbe, version = build_game.disc_version(disc)
work = root / "private" / ("switch-program-" + uuid.uuid4().hex[:8])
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

# Emit relative path from repo root so Docker (-v $REPO:/w) resolves it cleanly.
rel_gen = generated.relative_to(root).as_posix()
meta_file.write_text(
    f"RECOMP_PROGRAM_DIR='{rel_gen}'\n"
    f"RECOMP_PROGRAM_MANIFEST_SHA256='{manifest}'\n"
    f"RECOMP_PROGRAM_EBP_EXPECTED='{ebp}'\n"
    f"RECOMP_DOA3_JP='{'ON' if version['jp'] else 'OFF'}'\n"
    f"RECOMP_DOA3_EUR='{'ON' if version['eur'] else 'OFF'}'\n",
    encoding="utf-8",
)
PYEOF
# shellcheck disable=SC1090
source "$META_FILE"
export RECOMP_PROGRAM_DIR RECOMP_PROGRAM_MANIFEST_SHA256 RECOMP_PROGRAM_EBP_EXPECTED RECOMP_DOA3_JP RECOMP_DOA3_EUR

if [ -f "${DEVKITPRO:-/opt/devkitpro}/cmake/Switch.cmake" ]; then
    exec platform/switch/make_nro.sh dist
else
    exec platform/switch/build_switch_docker.sh dist
fi
