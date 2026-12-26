#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""CI helper: verify Nintendo Switch BYOD AOT build with a ROM-free synthetic stub."""
import hashlib
import os
import subprocess
from pathlib import Path

stub = Path("/tmp/tenshin-switch-aot-stub")
stub.mkdir(parents=True, exist_ok=True)
(stub / "recomp_funcs.h").write_text(
    "#ifndef RECOMP_FUNCS_H\n#define RECOMP_FUNCS_H\nvoid sub_00010000(void);\n#endif\n",
    encoding="utf-8",
)
(stub / "recomp_0000.c").write_text(
    '#include "recomp_funcs.h"\nvoid sub_00010000(void) {}\n',
    encoding="utf-8",
)
(stub / "recomp_dispatch.c").write_text(
    '#include "runtime.h"\nRecompFunction recomp_lookup(uint32_t a) { (void)a; return NULL; }\n',
    encoding="utf-8",
)
members = [stub / "recomp_0000.c", stub / "recomp_dispatch.c", stub / "recomp_funcs.h"]
manifest = "".join(
    f"{p.name}\t{p.stat().st_size}\t{hashlib.sha256(p.read_bytes()).hexdigest()}\n"
    for p in members
)
mhash = hashlib.sha256(manifest.encode("utf-8")).hexdigest()

subprocess.check_call([
    "cmake", "-S", "/w/recomp-runtime", "-B", "/tmp/build-switch-aot-check", "-G", "Ninja",
    "-DCMAKE_TOOLCHAIN_FILE=/opt/devkitpro/cmake/Switch.cmake",
    "-DCMAKE_BUILD_TYPE=Release",
    "-DRECOMP_APP_VERSION=1.3.0",
    "-DRECOMP_SWITCH_VULKAN=ON",
    "-DRECOMP_TURBO_VULKAN_DIR=/w/build-switch/deps/turbo-switch-vulkan-v2.0",
    "-DRECOMP_VULKAN_HEADERS_DIR=/w/build-switch/deps/Vulkan-Headers-1.4.304/include",
    f"-DRECOMP_PROGRAM_DIR={stub}",
    f"-DRECOMP_PROGRAM_MANIFEST_SHA256={mhash}",
    "-DRECOMP_PROGRAM_EBP_EXPECTED=0",
    "-DRECOMP_NETPLAY_VERSION=ci-switch-aot",
])
subprocess.check_call([
    "cmake", "--build", "/tmp/build-switch-aot-check",
    "--target", "projecttenshin_switch",
    "-j", str(os.cpu_count() or 4),
])
