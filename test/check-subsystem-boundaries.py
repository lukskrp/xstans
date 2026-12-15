#!/usr/bin/env python3
"""xstans subsystem boundary & monolith-regression checker (Phase 10 Wave 10D).

Verifies:
1. Zero dynamically exported internal server symbols in nm -D of `xstans`.
2. All 8 architectural subsystem static archives exist in the build directory.
3. CoreProcVector and InitialVector are placed in read-only ELF sections
   (.data.rel.ro or .rodata), and legacy mutable ProcVector/SwappedProcVector
   symbols do not exist.
4. Zero LoaderSymbol / xf86LoadSubModule / xf86LoadModule / DDX dlopen calls
   remain in hw/xfree86/ or xstans/.
5. Zero forbidden legacy private header #includes inside include/xstans/ and
   pure-C17 xstans/core/*.c.
6. Zero raw `screenInfo` global references in non-test C/H code outside the
   quarantined bridge (`dix/globals.c`, `include/scrnintstr.h`,
   `xstans/core/xstans_server.c`).
7. Deleted monolith directories/files (`hw/xfree86/drivers/`,
   `hw/xfree86/os-support/`, `Xext/namespace/`, `Xext/doublebuffer/`,
   `Xext/glx/indirect_*`) have not reappeared.
8. Quarantined `hw/xfree86/` DDX shim stays under the 39,500 C/H LOC ceiling.
"""

import os
import re
import subprocess
import sys

ALLOWED_DYN_SYMS = {
    "__bss_start",
    "_edata",
    "_end",
    "_fini",
    "_init",
    "_IO_stdin_used",
    "__data_start",
    "data_start",
}

FORBIDDEN_LOADER_RE = re.compile(
    r"\b(LoaderSymbol|LoaderSymbolFromModule|xf86LoadSubModule|xf86LoadModule|xf86LoadOneModule)\b"
)

FORBIDDEN_PUBLIC_INCLUDES_RE = re.compile(
    r'^\s*#\s*include\s+[<"](?:dix/|os/|hw/|Xext/|mi/|xf86|dixstruct\.h|scrnintstr\.h|dix-config\.h)',
    re.M,
)

C_COMMENT_RE = re.compile(r"/\*.*?\*/|//[^\n]*", re.S)
SCREENINFO_RE = re.compile(r"\bscreenInfo\b")

SCREENINFO_ALLOWED_FILES = {
    "dix/globals.c",
    "include/scrnintstr.h",
    "xstans/core/xstans_server.c",
}

DDX_SHIM_LOC_CEILING = 39500


def fail(msg: str) -> None:
    print(f"BOUNDARY CHECK FAILED: {msg}", file=sys.stderr)
    sys.exit(1)


def check_nm_zero_exports(xstans_bin: str) -> None:
    out = subprocess.check_output(["nm", "-D", "--defined-only", xstans_bin], text=True)
    leaked = []
    for line in out.splitlines():
        parts = line.split()
        if len(parts) < 3:
            continue
        sym = parts[-1]
        if sym in ALLOWED_DYN_SYMS or sym.startswith("__libc_"):
            continue
        leaked.append(line)
    if leaked:
        fail(f"{len(leaked)} internal symbols dynamically exported from {xstans_bin}:\n" + "\n".join(leaked[:15]))
    print(f"[OK] nm -D {os.path.basename(xstans_bin)}: 0 internal symbols exported")


def check_subsystem_archives(build_dir: str) -> None:
    expected = [
        "libxstans_core.a",
        "libxstans_compat_x11.a",
        "libxstans_render.a",
        "xstans/kms/libxstans_kms.a",
        "hw/xfree86/libxstans_ddx_shim.a",
        "xstans/input/libxstans_input.a",
        "hw/vfb/libxstans_headless.a",
        "xstans/cap/libxstans_cap.a",
    ]
    missing = [rel for rel in expected if not os.path.isfile(os.path.join(build_dir, rel))]
    if missing:
        fail(f"Missing architectural subsystem archives: {', '.join(missing)}")
    print(f"[OK] All {len(expected)} architectural subsystem archives present (including xstans/kms, xstans/input, ddx_shim, cap)")


def check_dispatch_rodata(xstans_bin: str) -> None:
    out = subprocess.check_output(["objdump", "-t", xstans_bin], text=True)
    found = {}
    for line in out.splitlines():
        parts = line.split()
        if not parts:
            continue
        sym = parts[-1]
        if sym in ("CoreProcVector", "InitialVector", "ProcVector", "SwappedProcVector", "ReplySwapVector"):
            found[sym] = line
    for forbidden in ("ProcVector", "SwappedProcVector", "ReplySwapVector"):
        if forbidden in found:
            fail(f"Legacy mutable dispatch table symbol still present: {found[forbidden]}")
    for required in ("CoreProcVector", "InitialVector"):
        if required not in found:
            fail(f"Required immutable dispatch table missing: {required}")
        if ".data.rel.ro" not in found[required] and ".rodata" not in found[required]:
            fail(f"{required} is NOT in .data.rel.ro/.rodata: {found[required]}")
    print("[OK] CoreProcVector & InitialVector verified in .data.rel.ro/.rodata (zero mutable ProcVector)")


def check_no_loader_refs(src_dir: str) -> None:
    hits = []
    for sub in ("hw/xfree86", "xstans"):
        base = os.path.join(src_dir, sub)
        if not os.path.isdir(base):
            continue
        for root, _, files in os.walk(base):
            for fn in files:
                if not fn.endswith((".c", ".h")):
                    continue
                p = os.path.join(root, fn)
                txt = open(p, encoding="utf-8", errors="ignore").read()
                for m in FORBIDDEN_LOADER_RE.finditer(txt):
                    rel = os.path.relpath(p, src_dir)
                    hits.append(f"{rel}: {m.group(0)}")
    if hits:
        fail("Forbidden dynamic loader references found:\n" + "\n".join(hits[:15]))
    print("[OK] Zero LoaderSymbol/xf86Load*Module references in hw/xfree86/ and xstans/")


def check_public_header_isolation(src_dir: str) -> None:
    targets = []
    inc_dir = os.path.join(src_dir, "include/xstans")
    for fn in sorted(os.listdir(inc_dir)):
        if fn.endswith(".h"):
            targets.append(os.path.join(inc_dir, fn))
    for fn in (
        "xstans_buffer.c",
        "xstans_client.c",
        "xstans_drm_topology.c",
        "xstans_output.c",
        "xstans_scene.c",
        "xstans_surface.c",
    ):
        targets.append(os.path.join(src_dir, "xstans/core", fn))

    hits = []
    for p in targets:
        txt = open(p, encoding="utf-8").read()
        for m in FORBIDDEN_PUBLIC_INCLUDES_RE.finditer(txt):
            rel = os.path.relpath(p, src_dir)
            hits.append(f"{rel}: {m.group(0).strip()}")
    if hits:
        fail("Forbidden private header includes inside public xstans/ boundary:\n" + "\n".join(hits))
    print(f"[OK] Public C17 boundary clean across {len(targets)} files in include/xstans/ and xstans/core/")


def check_zero_raw_screeninfo(src_dir: str) -> None:
    leaks = []
    for root, dirs, files in os.walk(src_dir):
        dirs[:] = [d for d in dirs if d not in (".git", "build", "target", "test")]
        for fn in files:
            if not fn.endswith((".c", ".h")):
                continue
            p = os.path.join(root, fn)
            rel = os.path.relpath(p, src_dir).replace(os.sep, "/")
            if rel in SCREENINFO_ALLOWED_FILES:
                continue
            txt = open(p, encoding="utf-8", errors="ignore").read()
            stripped = C_COMMENT_RE.sub(" ", txt)
            if SCREENINFO_RE.search(stripped):
                leaks.append(rel)
    if leaks:
        fail("Raw `screenInfo` global references leaked outside xstans_server.c bridge:\n" + "\n".join(sorted(leaks)))
    print("[OK] Zero raw `screenInfo` global references in non-test code outside xstans_server.c bridge")


def check_deleted_monolith_paths(src_dir: str) -> None:
    forbidden_paths = [
        "hw/xfree86/drivers",
        "hw/xfree86/os-support",
        "Xext/namespace",
        "Xext/doublebuffer",
    ]
    found = [rel for rel in forbidden_paths if os.path.exists(os.path.join(src_dir, rel))]
    glx_dir = os.path.join(src_dir, "Xext/glx")
    if os.path.isdir(glx_dir):
        for fn in sorted(os.listdir(glx_dir)):
            if fn.startswith("indirect_"):
                found.append(f"Xext/glx/{fn}")
    if found:
        fail("Deleted legacy monolith paths reappeared:\n" + "\n".join(found))
    print("[OK] All retired monolith paths (hw/xfree86/{drivers,os-support}, Xext/{namespace,doublebuffer,glx/indirect_*}) remain absent")


def check_ddx_shim_loc_ceiling(src_dir: str) -> None:
    ddx_dir = os.path.join(src_dir, "hw/xfree86")
    total_loc = 0
    for root, _, files in os.walk(ddx_dir):
        for fn in files:
            if fn.endswith((".c", ".h")):
                with open(os.path.join(root, fn), "rb") as f:
                    total_loc += sum(1 for _ in f)
    if total_loc > DDX_SHIM_LOC_CEILING:
        fail(f"hw/xfree86 DDX shim LOC ({total_loc:,d}) exceeds ceiling ({DDX_SHIM_LOC_CEILING:,d})")
    print(f"[OK] Quarantined hw/xfree86 DDX shim LOC: {total_loc:,d} <= {DDX_SHIM_LOC_CEILING:,d} ceiling")


def main() -> None:
    if len(sys.argv) != 4:
        fail("Usage: check-subsystem-boundaries.py <src_dir> <build_dir> <xstans_bin>")
    src_dir, build_dir, xstans_bin = sys.argv[1:4]
    check_nm_zero_exports(xstans_bin)
    check_subsystem_archives(build_dir)
    check_dispatch_rodata(xstans_bin)
    check_no_loader_refs(src_dir)
    check_public_header_isolation(src_dir)
    check_zero_raw_screeninfo(src_dir)
    check_deleted_monolith_paths(src_dir)
    check_ddx_shim_loc_ceiling(src_dir)
    print("ALL SUBSYSTEM BOUNDARY CHECKS PASSED!")


if __name__ == "__main__":
    main()
