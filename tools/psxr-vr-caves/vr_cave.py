# SPDX-FileCopyrightText: 2026 PSXR contributors
# SPDX-License-Identifier: GPL-3.0
"""PSXR: assemble an EE code cave and print it as a VR profile's camera.silence words.

    python3 tools/psxr-vr-caves/vr_cave.py CAVE.s CAVE_ADDR [SITE_ADDR SITE_ORIGINAL [jal]]

CAVE.s is MIPS (R5900 subset: no MMI, no VU0 macro ops) for llvm-mc (mips64el, mips3). The cave's words go in
with off 0 (the ledger writes them on arm and clears them after a disarm); the site word (the game's own
instruction replaced by `j CAVE_ADDR`, or `jal` where the site was a call) goes in with its original value as off, so a disarm puts the game back.
Desktop development tool only.
"""
import os, struct, subprocess, sys, tempfile

def main():
    src, cave = sys.argv[1], int(sys.argv[2], 16)
    with tempfile.TemporaryDirectory() as d:
        obj, binf = os.path.join(d, 'c.o'), os.path.join(d, 'c.bin')
        subprocess.run(['llvm-mc', '-triple=mips64el', '-mcpu=mips3', '-filetype=obj', src, '-o', obj], check=True)
        subprocess.run(['llvm-objcopy', '-O', 'binary', '--only-section=.text', obj, binf], check=True)
        data = open(binf, 'rb').read()
    words = struct.unpack('<%dI' % (len(data) // 4), data)
    print('    # %d cave words at 0x%08X-0x%08X (%s)' % (len(words), cave, cave + 4 * len(words) - 1, os.path.basename(src)))
    for i, w in enumerate(words):
        print('      - { address: 0x%08X, on: 0x%08X, off: 0x00000000 }' % (cave + 4 * i, w))
    if len(sys.argv) >= 5:
        site, original = int(sys.argv[3], 16), int(sys.argv[4], 16)
        call = len(sys.argv) >= 6 and sys.argv[5] == 'jal'
        print('    # the hook: %s 0x%08X in place of 0x%08X' % ('jal' if call else 'j', cave, original))
        print('      - { address: 0x%08X, on: 0x%08X, off: 0x%08X }' % (site, (0x0C000000 if call else 0x08000000) | (cave >> 2), original))

if __name__ == '__main__':
    main()
