# SPDX-FileCopyrightText: 2026 PSXR contributors
# SPDX-License-Identifier: GPL-3.0
#
# Dragon Quest VIII (USA, SLUS-21207): head-look cave for PSXR Immersive (bin/resources/vr-profiles/SLUS-21207.yaml).
# Placed at 0x000F2000 (EE RAM 0xA0000-0xFFFFF is unused by the game); entered from 0x00167C74, the epilogue of the
# field camera's update, where `ld $ra, 80($sp)` (0xDFBF0050) becomes `j 0x000F2000` and 0x00167C78
# (`lwc1 $f20, 0($sp)`) runs in the delay slot.
# $19 = the camera object; its basis rows at +0x10 (right), +0x20 (up), +0x30 (back), world space, already
# re-orthogonalised by the game. The basis M at 0x000F2200 (three vec4 rows, written by the camera driver every
# vsync: the transposed head rotation, identity when Immersive is off) turns them:
#   new row j = M[j].x * row0 + M[j].y * row1 + M[j].z * row2
# The game then builds its view matrix from these rows and the eye, so the world turns about the eye and the 2D
# HUD, drawn without the camera, stays put. Only caller-saved registers are used ($8, $9, $f4-$f17).
# Assemble: llvm-mc -triple=mips64el -mcpu=mips3 -filetype=obj (see vr_cave.py).
  .set noreorder
  .set noat
  # A camera on the stack is one the game makes for a frame to draw a model of the display with: the compass's
  # (0x0021C5A4). It stays where the game puts it in the view, whichever way the head looks, and isn't counted.
  subu  $8, $19, $29
  sltiu $8, $8, 0x1000
  bnez  $8, done
  lui   $8, 0x000F
  ori   $8, $8, 0x2200
  # run counter at 0x000F2240: the driver calls a frame tracked only while this keeps moving
  lw    $9, 0x40($8)
  addiu $9, $9, 1
  sw    $9, 0x40($8)
  lwc1  $f4, 0x10($19)
  lwc1  $f5, 0x14($19)
  lwc1  $f6, 0x18($19)
  lwc1  $f7, 0x20($19)
  lwc1  $f8, 0x24($19)
  lwc1  $f9, 0x28($19)
  lwc1  $f10, 0x30($19)
  lwc1  $f11, 0x34($19)
  lwc1  $f12, 0x38($19)
  # new row 0
  lwc1  $f13, 0($8)
  lwc1  $f14, 4($8)
  lwc1  $f15, 8($8)
  mul.s $f16, $f13, $f4
  mul.s $f17, $f14, $f7
  add.s $f16, $f16, $f17
  mul.s $f17, $f15, $f10
  add.s $f16, $f16, $f17
  swc1  $f16, 16($19)
  mul.s $f16, $f13, $f5
  mul.s $f17, $f14, $f8
  add.s $f16, $f16, $f17
  mul.s $f17, $f15, $f11
  add.s $f16, $f16, $f17
  swc1  $f16, 20($19)
  mul.s $f16, $f13, $f6
  mul.s $f17, $f14, $f9
  add.s $f16, $f16, $f17
  mul.s $f17, $f15, $f12
  add.s $f16, $f16, $f17
  swc1  $f16, 24($19)
  # new row 1
  lwc1  $f13, 16($8)
  lwc1  $f14, 20($8)
  lwc1  $f15, 24($8)
  mul.s $f16, $f13, $f4
  mul.s $f17, $f14, $f7
  add.s $f16, $f16, $f17
  mul.s $f17, $f15, $f10
  add.s $f16, $f16, $f17
  swc1  $f16, 32($19)
  mul.s $f16, $f13, $f5
  mul.s $f17, $f14, $f8
  add.s $f16, $f16, $f17
  mul.s $f17, $f15, $f11
  add.s $f16, $f16, $f17
  swc1  $f16, 36($19)
  mul.s $f16, $f13, $f6
  mul.s $f17, $f14, $f9
  add.s $f16, $f16, $f17
  mul.s $f17, $f15, $f12
  add.s $f16, $f16, $f17
  swc1  $f16, 40($19)
  # new row 2
  lwc1  $f13, 32($8)
  lwc1  $f14, 36($8)
  lwc1  $f15, 40($8)
  mul.s $f16, $f13, $f4
  mul.s $f17, $f14, $f7
  add.s $f16, $f16, $f17
  mul.s $f17, $f15, $f10
  add.s $f16, $f16, $f17
  swc1  $f16, 48($19)
  mul.s $f16, $f13, $f5
  mul.s $f17, $f14, $f8
  add.s $f16, $f16, $f17
  mul.s $f17, $f15, $f11
  add.s $f16, $f16, $f17
  swc1  $f16, 52($19)
  mul.s $f16, $f13, $f6
  mul.s $f17, $f14, $f9
  add.s $f16, $f16, $f17
  mul.s $f17, $f15, $f12
  add.s $f16, $f16, $f17
  swc1  $f16, 56($19)
  # Camera Pullback: how far back the camera sits (game units at 0x000F2244, written by the driver) along the
  # game's own axis, in the turned camera's axes: pullback * the third column of M. Kept with the camera object it
  # was for, one of four places by the run counter, for the second cave below (SLUS-21207-view.s).
  lwc1  $f13, 0x44($8)
  lwc1  $f4, 0x08($8)
  lwc1  $f5, 0x18($8)
  lwc1  $f6, 0x28($8)
  mul.s $f4, $f4, $f13
  mul.s $f5, $f5, $f13
  mul.s $f6, $f6, $f13
  andi  $9, $9, 3
  sll   $9, $9, 4
  addu  $9, $9, $8
  swc1  $f4, 0x54($9)
  swc1  $f5, 0x58($9)
  swc1  $f6, 0x5C($9)
  sw    $19, 0x50($9)
done:
  # back to the game: the instruction the hook replaced, then the one after the delay slot
  ld    $31, 80($29)
  j     0x00167C7C
  nop
