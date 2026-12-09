# SPDX-FileCopyrightText: 2026 PSXR contributors
# SPDX-License-Identifier: GPL-3.0
# PSXR: finding a PS2 game's camera for a VR profile (desktop development tool; see bin/resources/vr-profiles/SLUS-21207.md).
# Static xrefs in EE code: instructions that form an absolute address in [LO, HI) via lui+imm (load/store/addiu/ori).
#   xref.py EE.bin LO HI [CODE_LO CODE_HI]
import struct, sys
d = open(sys.argv[1], 'rb').read()
lo, hi = int(sys.argv[2], 16), int(sys.argv[3], 16)
clo = int(sys.argv[4], 16) if len(sys.argv) > 4 else 0x100000
chi = int(sys.argv[5], 16) if len(sys.argv) > 5 else 0x400000
words = struct.unpack_from('<%dI' % ((chi - clo) // 4), d, clo)
names = {0x23: 'lw', 0x2b: 'sw', 0x31: 'lwc1', 0x39: 'swc1', 0x1e: 'lq', 0x1f: 'sq', 0x36: 'lqc2', 0x3e: 'sqc2',
         0x09: 'addiu', 0x0d: 'ori', 0x20: 'lb', 0x24: 'lbu', 0x21: 'lh', 0x25: 'lhu', 0x28: 'sb', 0x29: 'sh', 0x37: 'ld', 0x3f: 'sd'}
for i, w in enumerate(words):
    if (w >> 26) != 0x0f:  # lui
        continue
    rt = (w >> 16) & 31
    upper = (w & 0xffff) << 16
    for j in range(1, 12):
        if i + j >= len(words): break
        x = words[i + j]
        op = x >> 26
        rs = (x >> 21) & 31
        if op in names and rs == rt:
            imm = x & 0xffff
            if op == 0x0d:
                a = upper | imm
            else:
                a = (upper + (imm - 0x10000 if imm & 0x8000 else imm)) & 0xffffffff
            if lo <= a < hi:
                print('%08X: lui r%d,0x%04X ... %08X: %s r%d <- 0x%08X' % (clo + i * 4, rt, w & 0xffff, clo + (i + j) * 4, names[op], (x >> 16) & 31, a))
        # stop if rt is overwritten
        if op in (0x0f, 0x09, 0x0d, 0x23, 0x1e, 0x37) and ((x >> 16) & 31) == rt and not (op in (0x09, 0x0d) and rs == rt):
            break
