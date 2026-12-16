# src/vr_shared

Azahar VR's VR menu: `src/frame_xr/menu/tab_menu.cpp` and every file it pulls in, at Azahar
VR's own paths (frame_xr/, common/, video_core/). Never edit them here.

- `MANIFEST`: each file, the Azahar VR commit, its hash there and its hash here.
- `check_manifest.cmake`: ctest `vr_shared_manifest`. Fails when a file differs from MANIFEST,
  is gone, or isn't in it.
- `refresh.py`: copies the files again from an Azahar VR clone (read only, `git show`), applies
  `patches/`, writes MANIFEST. `--check` compares with Azahar VR without writing.
- `PATCHES.md`: why each patch is there.

Also the memory watch (`frame_xr/mem_watch.h`, with Azahar's test in `tests/frame_xr/`, built with
the few Catch2 macros in `src/vr/tests/catch2`) and `common/transient_memory.h`: pcsx2-qt's
`PSXR/frame_memwarn.cpp` reads the launcher's scope with them.

What the files read from Azahar VR's `common/` (`alt_core_types.h`, `frame_product.h`,
`game_system.h`, `console_group.h`, and `video_core/custom_textures/preload_budget.h`) isn't
copied: each app has its own. PSXR's are in
`src/vr/shared_menu/host/common/`, found first on the include path.

Each app has its own adapter: PSXR's is `src/vr/shared_menu/` (the rows it shows, the model,
the panel's input).

    src/vr_shared/refresh.py                 # copy at MANIFEST's commit
    src/vr_shared/refresh.py --commit <sha>  # move to another Azahar VR commit
    src/vr_shared/refresh.py --check         # compare with Azahar VR, write nothing
