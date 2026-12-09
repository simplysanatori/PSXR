# SPDX-FileCopyrightText: 2026 PSXR contributors
# SPDX-License-Identifier: GPL-3.0
# PSXR: finding a PS2 game's camera for a VR profile (desktop development tool; see bin/resources/vr-profiles/SLUS-21207.md).
# Floats of an EE range across dumps: region.py START END dump...
import array, sys, struct
s, e = int(sys.argv[1], 16), int(sys.argv[2], 16)
ds = [open(f, 'rb').read() for f in sys.argv[3:]]
for a in range(s, e, 4):
    vals = [struct.unpack_from('<f', d, a)[0] for d in ds]
    ints = [struct.unpack_from('<I', d, a)[0] for d in ds]
    mark = '' if all(v == ints[0] for v in ints) else ' *'
    print('%08X' % a, ' '.join('%12.4f' % v for v in vals), ' '.join('%08X' % i for i in ints[:2]), mark)
