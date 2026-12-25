# SPDX-FileCopyrightText: 2026 PSXR contributors
# SPDX-License-Identifier: GPL-3.0
#
# Dragon Quest VIII (USA, SLUS-21207): the picture's size in Immersive (bin/resources/vr-profiles/SLUS-21207.yaml).
# Placed at 0x000F2300; entered from 0x00157F7C, in the function that makes a camera's projection (0x00157E80), right
# after its two scales are stored: `jal 0x0013E800` (0x0C04FA00) becomes `jal 0x000F2300`, and this cave ends in a jump
# there. Everything after it, the culling planes too, is made from the two values changed here.
# $17 = the render view: the scale across at 0xF0 (height over width / tan of half the field of view), up and down at
# 0x104. The field of view the game keeps at 0x10 stays its own, so nothing adds up.
# The function has two callers: 0x00144B70 (every camera the game draws with) and 0x0021C6BC (the compass, which keeps
# its size). The caller's return address is at 0x40($29).
# 0x000F2248: what the two are multiplied with (across, up and down), written by the driver; 0: the game's own.
# Assemble: vr_cave.py SLUS-21207-lens.s 000F2300 00157F7C 0C04FA00 jal
  .set noreorder
  .set noat
  lw    $8, 0x40($29)
  lui   $9, 0x0014
  ori   $9, $9, 0x4B78
  bne   $8, $9, out
  lui   $9, 0x000F
  lw    $8, 0x2248($9)
  beqz  $8, out
  lwc1  $f4, 0x2248($9)
  lwc1  $f5, 0x224C($9)
  lwc1  $f6, 0xF0($17)
  lwc1  $f7, 0x104($17)
  mul.s $f6, $f6, $f4
  mul.s $f7, $f7, $f5
  swc1  $f6, 0xF0($17)
  swc1  $f7, 0x104($17)
out:
  j     0x0013E800
  nop
