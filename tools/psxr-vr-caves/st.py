# SPDX-FileCopyrightText: 2026 PSXR contributors
# SPDX-License-Identifier: GPL-3.0
# PSXR: finding a PS2 game's camera for a VR profile (desktop development tool; see bin/resources/vr-profiles/SLUS-21207.md).
# PSXR ps2-immersive lane: read ARMSX2 libretro save states (8-byte length + zstd zip).
#   st.py shot STATE OUT.png       the state's screenshot
#   st.py ee STATE OUT.bin         EE main RAM (32 MB)
import io, struct, sys, zipfile

def open_state(path):
    d = open(path, 'rb').read()
    n = struct.unpack('<Q', d[:8])[0]
    return zipfile.ZipFile(io.BytesIO(d[8:8 + n]))

def member(path, name):
    return open_state(path).read(name)

if __name__ == '__main__':
    cmd, path, out = sys.argv[1:4]
    name = {'shot': 'Screenshot.png', 'ee': 'eeMemory.bin', 'vu1': 'vu1Memory.bin', 'sp': 'Scratchpad.bin'}[cmd]
    open(out, 'wb').write(member(path, name))
