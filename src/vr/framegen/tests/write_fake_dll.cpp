// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later
// PSXR frame gen, tests only: writes the stand-in DLL (fake_dll.h) for a host run
// (PSXR_LSFG_DLL=<file>). Never installed or shipped.

#include <cstdio>
#include <cstring>

#include "vr/framegen/tests/fake_dll.h"

int main(int argc, char** argv) {
    const bool dxbc = argc == 3 && std::strcmp(argv[2], "dxbc") == 0; // as since 2026-12-20
    if (argc != 2 && !dxbc) {
        std::fprintf(stderr, "usage: %s OUT.dll [dxbc]\n", argv[0]);
        return 2;
    }
    return PSXR::VR::FrameGen::Test::WriteFakeLosslessDll(argv[1], 0, dxbc) ? 0 : 1;
}
