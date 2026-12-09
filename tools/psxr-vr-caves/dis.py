# SPDX-FileCopyrightText: 2026 PSXR contributors
# SPDX-License-Identifier: GPL-3.0
# PSXR: finding a PS2 game's camera for a VR profile (desktop development tool; see bin/resources/vr-profiles/SLUS-21207.md).
# dis.py EE.bin START END: EE code through llvm-mc (mips64el, mips3); R5900-only ops come out as .word.
import struct, subprocess, sys
d = open(sys.argv[1], 'rb').read()
s, e = int(sys.argv[2], 16), int(sys.argv[3], 16)
out = []
for a in range(s, e, 4):
    w = struct.unpack_from('<I', d, a)[0]
    r = subprocess.run(['llvm-mc', '--disassemble', '-triple=mips64el', '-mcpu=mips3'],
                       input=' '.join('0x%02x' % b for b in d[a:a + 4]), capture_output=True, text=True)
    txt = ' '.join(l.strip() for l in r.stdout.splitlines() if l.strip() and not l.strip().startswith('.text'))
    if not txt:
        op = w >> 26
        txt = {0x1e: 'lq', 0x1f: 'sq', 0x36: 'lqc2', 0x3e: 'sqc2', 0x12: 'cop2', 0x1c: 'mmi'}.get(op, '?')
        if op in (0x1e, 0x1f, 0x36, 0x3e):
            imm = w & 0xffff
            imm = imm - 0x10000 if imm & 0x8000 else imm
            txt += ' $%d, %d($%d)' % ((w >> 16) & 31, imm, (w >> 21) & 31)
    print('%08X: %08X  %s' % (a, w, txt))
