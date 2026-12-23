#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 PSXR contributors
# SPDX-License-Identifier: GPL-3.0-or-later
"""Copies Azahar VR's VR menu into src/vr_shared, byte for byte, at Azahar's own paths.

Desktop dev tool. Reads Azahar with `git show` only (its folders are never written).

  refresh.py                      copy again at MANIFEST's commit, apply patches/, write MANIFEST
  refresh.py --commit REV         the same from another Azahar commit
  refresh.py --closure            the file list again too: menu/tab_menu.cpp and every file it
                                  includes, as MANIFEST lists them (a .cpp for each .h of frame_xr)
  refresh.py --check              copy nothing: fail if a file here is not Azahar's at MANIFEST's
                                  commit with patches/ applied (the ctest check needs no Azahar)

What is copied: frame_xr/menu/tab_menu.cpp's include closure inside frame_xr/ (and EXTRA_SOURCES,
.cpp files named after no header), and the headers
outside frame_xr/ it includes, except those the host supplies itself (HOST_HEADERS: PSXR's own
are in src/vr/shared_menu/host/). Patches are applied in name order with `patch -p1` from this
folder; PATCHES.md says why each one is there.
"""

import argparse
import hashlib
import os
import re
import subprocess
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
MANIFEST = os.path.join(HERE, "MANIFEST")
PATCHES = os.path.join(HERE, "patches")
DEFAULT_AZAHAR = os.path.expanduser("~/Documents/Projects/AzaharVR/worktrees/rc3")
DEFAULT_COMMIT = "c00087c07"
ROOT_FILE = "frame_xr/menu/tab_menu.cpp"
# Sources whose header has another name: gba_drawing.cpp defines what ds_drawing.h declares.
# cover_art.cpp: the Games tab's covers as a tile draws them (the host makes them; tab_menu.cpp
# only draws GameEntry::cover). PSXR next-rows: and the Stats tab's rows (vis/stats_rows.cpp,
# which tab_menu.cpp doesn't include: the host builds the rows and the menu draws them).
# PSXR next-rows: and Dynamic Resolution's controller (dynamic_resolution.cpp; PSXR feeds it each
# second and applies its steps: src/vr/dynamic_res).
# PSXR next-visuals: the stats panel's drawing (vis/panel_art.cpp) and where it goes
# (vis/stats_place.cpp), which PSXR's stats overlay uses (src/vr/vis); Flat's Menu held 3 s
# (input/flat_vr_hold.h, a header alone), which pcsx2-qt/PSXR/PsxrFlatVr.cpp uses. Show
# Controllers: the controller models' converter (core/frame_controller_models.*, the owner's
# GPLv3 one, with the common/common_types.h it includes) and their reader (vis/model_file.cpp),
# src/vr/vis's psxr_vr_models; their drawing's rules (vis/model_plane.h: Controllers in Front,
# the occluders, the eye planes) and shaders (vis/model_shaders.h), which src/vr/vis's
# controller pass uses. PSXR next-files: the game keyboard's content and drawing
# (menu/swkbd_model.*, swkbd_view.*), which PSXR's keyboard over the menu shows (Search, Add Cheat:
# src/vr/shared_menu/menu_keyboard.cpp), and Add Cheat's name check and toast text
# (menu/cheat_entry.*). Outside frame_xr/ nothing is followed, so both halves are named.
EXTRA_SOURCES = ["frame_xr/menu/gba_drawing.cpp", "frame_xr/menu/cover_art.cpp",
                 "frame_xr/vis/stats_rows.cpp", "frame_xr/vis/panel_art.cpp",
                 "frame_xr/vis/stats_place.cpp", "frame_xr/input/flat_vr_hold.h",
                 "core/frame_controller_models.cpp", "core/frame_controller_models.h",
                 "common/common_types.h", "frame_xr/vis/model_file.cpp",
                 "frame_xr/dynamic_resolution.cpp",
                 # PSXR next-optimize-run: the Graphics tab's Optimize (its probe, the running app's
                 # half and its test); src/vr/dynamic_res feeds it.
                 "frame_xr/optimize_probe.cpp", "frame_xr/optimize_run.cpp",
                 "tests/frame_xr/optimize_probe.cpp",
                 # PSXR diorama: the layer stack and Auto Depth's router (src/vr/diorama).
                 "common/diorama_layers.h", "common/dynamic_depth_router.cpp",
                 "common/dynamic_depth_router.h",
                 "frame_xr/vis/model_plane.h", "frame_xr/vis/model_shaders.h",
                 # PSXR next-picture: Use All CPU Cores (the host widens at start, applies the
                 # setting on change; menu_settings.cpp's row, pcsx2-qt QtHost.cpp and PsxrDesktop).
                 "common/cpu_affinity.cpp", "common/cpu_affinity.h",
                 # PSXR next-picture: Black Frame Insertion's scheduler (session.cpp; std only).
                 "frame_xr/motion_clarity.h",
                 # PSXR next-files: the cheat keyboard and Add Cheat's boxes.
                 "frame_xr/menu/swkbd_view.cpp", "frame_xr/menu/cheat_entry.cpp",
                 # PSXR next-memory: the memory watch's rules and texts (pcsx2-qt/PSXR/frame_memwarn's
                 # thread reads the launcher's scope with them), its test (Catch2's macros from
                 # src/vr/tests/catch2), and the save states' memory held for a moment (std only).
                 "frame_xr/mem_watch.h", "tests/frame_xr/mem_watch.cpp", "common/transient_memory.h",
                 # PSXR next-optimize: Optimize for Frame, Azahar's texture pack converter (a PNG pack
                 # copied as ASTC KTX files) and the pair's rules (optimize.*), astcenc in 3rdparty;
                 # parts.* (a pack's parts and their order, the Customize page; src/vr/mods/pack_parts),
                 # whose choices' file the pair carries; the folder links
                 # (a header on Linux, junctions on Windows); Azahar's tests of both. The mods
                 # service runs it (src/vr/mods/optimize_*), PCSX2 reads the copies.
                 "core/custom_tex/convert.cpp", "core/custom_tex/convert.h",
                 "core/custom_tex/ktx_encode.cpp", "core/custom_tex/ktx_encode.h",
                 "core/custom_tex/optimize.cpp", "core/custom_tex/optimize.h",
                 "core/custom_tex/parts.h", "core/custom_tex/parts.cpp",
                 # layers.*: Enabled Textures, several packs on in one order (src/vr/mods/pack_layers);
                 # core/custom_tex/packs.h and download.h, which it reads, are the host's.
                 "core/custom_tex/layers.h", "core/custom_tex/layers.cpp",
                 "tests/core/custom_tex_parts.cpp", "common/folder_link.cpp", "common/folder_link.h",
                 "tests/core/custom_tex_convert.cpp", "tests/core/custom_tex_optimize.cpp",
                 # Turn Back On: the crash guard's files (src/vr/mods/crash_watch says when).
                 "core/mods/crash_guard.cpp", "core/mods/crash_guard.h"]
# The host's own versions (they name a host's consoles, product and settings; Azahar's log, its
# Windows strings and its art folder). Not copied, and their own includes not followed.
HOST_HEADERS = {
    "common/alt_core_types.h",
    "common/frame_product.h",
    "common/game_system.h",
    "common/console_group.h",
    "common/logging/log.h",
    "common/string_util.h",
    "frame_xr/picker/logo_loader.h",
    # PSXR next-optimize-run: what optimize_run.cpp reads of it (the toasts).
    "frame_xr/frame_xr.h",
    # PSXR next-rows: what dynamic_resolution.cpp reads of Azahar's common/ (host/common: the
    # setting, the user folder, an atomic write; the log above).
    "common/atomic_file.h",
    "common/file_util.h",
    "common/settings.h",
    # PSXR next-picture: what cpu_affinity.cpp reads of Azahar's test switches (the environment).
    "common/frame_test_switches.h",
    # PSXR next-memory: what mem_watch.h reads (the cgroup files, the GB texts): PSXR's port of
    # Azahar's preload budget (src/vr/mods/preload_budget.h) under Azahar's namespace.
    "video_core/custom_textures/preload_budget.h",
}
# What this tool writes besides the copies.
OWN_FILES = {"MANIFEST", "PATCHES.md", "README.md", "refresh.py", "check_manifest.cmake",
             "CMakeLists.txt"}
INCLUDE = re.compile(rb'^\s*#\s*include\s+"([^"]+)"', re.M)


def git_show(azahar, commit, path):
    r = subprocess.run(["git", "-C", azahar, "show", f"{commit}:src/{path}"],
                       capture_output=True)
    return r.stdout if r.returncode == 0 else None


def closure(azahar, commit):
    seen = {}
    todo = [ROOT_FILE] + EXTRA_SOURCES
    while todo:
        f = todo.pop()
        if f in seen or f in HOST_HEADERS:
            continue
        data = git_show(azahar, commit, f)
        if data is None:
            continue
        seen[f] = data
        if not f.startswith("frame_xr/"):
            continue  # the boundary: an outside header's own includes are the host's
        for inc in INCLUDE.findall(data):
            inc = inc.decode()
            todo.append(inc)
            if inc.startswith("frame_xr/") and inc.endswith(".h") and inc not in HOST_HEADERS:
                cpp = inc[:-2] + ".cpp"
                if git_show(azahar, commit, cpp) is not None:
                    todo.append(cpp)
    return sorted(f for f in seen if f not in HOST_HEADERS)


def read_manifest():
    entries, commit = [], None
    if not os.path.exists(MANIFEST):
        return entries, commit
    for line in open(MANIFEST, encoding="utf-8"):
        line = line.strip()
        if not line or line.startswith("#"):
            continue
        path, c, sha_azahar, sha_here = line.split()[:4]
        entries.append((path, c, sha_azahar, sha_here))
        commit = commit or c
    return entries, commit


def sha256(data):
    return hashlib.sha256(data).hexdigest()


def patch_files():
    if not os.path.isdir(PATCHES):
        return []
    return sorted(os.path.join(PATCHES, p) for p in os.listdir(PATCHES) if p.endswith(".patch"))


def build_tree(azahar, commit, paths, out):
    """Azahar's files under `out`, patches applied. Returns {path: azahar bytes}."""
    originals = {}
    for p in paths:
        data = git_show(azahar, commit, p)
        if data is None:
            sys.exit(f"refresh: {p} is not in Azahar at {commit}")
        originals[p] = data
        dest = os.path.join(out, p)
        os.makedirs(os.path.dirname(dest), exist_ok=True)
        with open(dest, "wb") as f:
            f.write(data)
    for patch in patch_files():
        r = subprocess.run(["patch", "-p1", "--no-backup-if-mismatch", "-s", "-d", out, "-i",
                            patch], capture_output=True, text=True)
        if r.returncode != 0:
            sys.exit(f"refresh: {os.path.basename(patch)} does not apply:\n{r.stdout}{r.stderr}")
    return originals


def shared_files_here():
    found = []
    for top in sorted(os.listdir(HERE)):
        full = os.path.join(HERE, top)
        if top in OWN_FILES or top == "patches" or top.startswith("."):
            continue
        if os.path.isdir(full):
            for d, _, files in os.walk(full):
                for name in files:
                    found.append(os.path.relpath(os.path.join(d, name), HERE))
        else:
            found.append(top)
    return sorted(found)


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("--azahar", default=DEFAULT_AZAHAR)
    ap.add_argument("--commit")
    ap.add_argument("--closure", action="store_true")
    ap.add_argument("--check", action="store_true")
    a = ap.parse_args()
    entries, manifest_commit = read_manifest()
    commit = a.commit or manifest_commit or DEFAULT_COMMIT
    full = subprocess.run(["git", "-C", a.azahar, "rev-parse", "--short=9", commit],
                          capture_output=True, text=True)
    if full.returncode != 0:
        sys.exit(f"refresh: no commit {commit} in {a.azahar}")
    commit = full.stdout.strip()
    paths = closure(a.azahar, commit) if (a.closure or not entries) else [e[0] for e in entries]

    with tempfile.TemporaryDirectory() as tmp:
        originals = build_tree(a.azahar, commit, paths, tmp)
        if a.check:
            bad = 0
            for p in paths:
                want = open(os.path.join(tmp, p), "rb").read()
                here = os.path.join(HERE, p)
                if not os.path.exists(here) or open(here, "rb").read() != want:
                    print(f"drifted: {p}")
                    bad += 1
            extra = sorted(set(shared_files_here()) - set(paths))
            for p in extra:
                print(f"not Azahar's (not in MANIFEST): {p}")
            print(f"refresh --check: {len(paths)} files at {commit}, {bad} drifted, "
                  f"{len(extra)} extra")
            return 1 if bad or extra else 0
        for p in shared_files_here():
            if p not in paths:
                os.remove(os.path.join(HERE, p))
        lines = [
            "# PSXR src/vr_shared: Azahar VR's VR menu, byte for byte at Azahar's own paths.",
            "# Written by refresh.py; check_manifest.cmake (ctest vr_shared_manifest) fails on drift.",
            "# Patched files: patches/ and PATCHES.md.",
            "# path  azahar_commit  sha256_at_azahar  sha256_here",
        ]
        for p in paths:
            data = open(os.path.join(tmp, p), "rb").read()
            dest = os.path.join(HERE, p)
            os.makedirs(os.path.dirname(dest), exist_ok=True)
            with open(dest, "wb") as f:
                f.write(data)
            lines.append(f"{p} {commit} {sha256(originals[p])} {sha256(data)}")
        with open(MANIFEST, "w", encoding="utf-8") as f:
            f.write("\n".join(lines) + "\n")
        patched = sum(1 for p in paths if originals[p] != open(os.path.join(HERE, p), "rb").read())
        print(f"refresh: {len(paths)} files from {a.azahar} at {commit}, {patched} patched, "
              f"{len(patch_files())} patch files")
    return 0


if __name__ == "__main__":
    sys.exit(main())
