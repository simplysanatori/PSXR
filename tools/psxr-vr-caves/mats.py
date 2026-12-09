# SPDX-FileCopyrightText: 2026 PSXR contributors
# SPDX-License-Identifier: GPL-3.0
# PSXR: finding a PS2 game's camera for a VR profile (desktop development tool; see bin/resources/vr-profiles/SLUS-21207.md).
# Orthonormal 3x3 rotation blocks (4x4 float matrices, 16-byte aligned) in EE dumps; prints those that differ.
import array, math, sys
def load(f):
    a = array.array('f'); a.frombytes(open(f, 'rb').read()); return a
def rot_at(m, i):
    r = [m[i + k] for k in (0, 1, 2, 4, 5, 6, 8, 9, 10)]
    if not all(math.isfinite(x) for x in r): return None
    for row in range(3):
        n = r[row*3]**2 + r[row*3+1]**2 + r[row*3+2]**2
        if abs(n - 1) > 2e-3: return None
    for a, b in ((0, 1), (0, 2), (1, 2)):
        d = sum(r[a*3+k]*r[b*3+k] for k in range(3))
        if abs(d) > 2e-3: return None
    if abs(r[0]-1) < 1e-6 and abs(r[4]-1) < 1e-6 and abs(r[8]-1) < 1e-6: return None  # identity
    return r
def yawpitch(r):
    # row-vector convention guess: forward = third row
    return math.degrees(math.atan2(r[6], r[8])), math.degrees(math.asin(max(-1, min(1, r[7]))))
dumps = [load(f) for f in sys.argv[1:]]
n = len(dumps[0])
for i in range(0, n - 16, 4):
    rs = [rot_at(d, i) for d in dumps]
    if rs[0] is None and rs[1] is None: continue
    if all(r == rs[0] for r in rs): continue
    s = []
    for r in rs:
        s.append('   ----   ' if r is None else 'y%7.2f p%6.2f' % yawpitch(r))
    print('%08X' % (i * 4), ' | '.join(s), ' w3=', ' '.join('%.1f,%.1f,%.1f' % (d[i+12], d[i+13], d[i+14]) for d in dumps))
