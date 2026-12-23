# SPDX-FileCopyrightText: 2026 PSXR contributors
# SPDX-License-Identifier: GPL-3.0
#
# Dragon Quest VIII (USA, SLUS-21207): Camera Pullback's cave (bin/resources/vr-profiles/SLUS-21207.yaml).
# Placed at 0x000F2400; entered from 0x001448C0, where the game hands a camera's view to the renderer: `jal 0x00157C20`
# (0x0C055F08) becomes `jal 0x000F2400`, and this cave ends in a jump there. That function builds everything the
# renderer has from the two values changed here: the view matrix, the projected ones and the culling planes.
# $16 = the camera object, $5 = its view matrix and $6 = its eye, both on the caller's stack (rebuilt every frame, so
# nothing adds up), $4 = the render view. The first cave (SLUS-21207.s) left each camera's move at 0x000F2250:
# { object, x, y, z in the camera's axes } four times, by the run counter at 0x000F2240. Newest first; a camera that
# never went through it is left alone.
# The matrix is v * M with the camera's axes in its columns: the last row loses the move, the eye gains it in the world.
# Assemble: vr_cave.py SLUS-21207-view.s 000F2400 001448C0 0C055F08 jal
  .set noreorder
  .set noat
  lui   $8, 0x000F
  ori   $8, $8, 0x2200
  lw    $9, 0x40($8)
  addiu $10, $0, 4
next:
  andi  $11, $9, 3
  sll   $11, $11, 4
  addu  $11, $11, $8
  lw    $12, 0x50($11)
  beq   $12, $16, found
  addiu $10, $10, -1
  bnez  $10, next
  addiu $9, $9, -1
  j     0x00157C20
  nop
found:
  lwc1  $f4, 0x54($11)
  lwc1  $f5, 0x58($11)
  lwc1  $f6, 0x5C($11)
  lwc1  $f7, 0x30($5)
  lwc1  $f8, 0x34($5)
  lwc1  $f9, 0x38($5)
  sub.s $f7, $f7, $f4
  sub.s $f8, $f8, $f5
  sub.s $f9, $f9, $f6
  swc1  $f7, 0x30($5)
  swc1  $f8, 0x34($5)
  swc1  $f9, 0x38($5)
  # the eye's x
  lwc1  $f7, 0x00($5)
  lwc1  $f8, 0x04($5)
  lwc1  $f9, 0x08($5)
  mul.s $f7, $f7, $f4
  mul.s $f8, $f8, $f5
  mul.s $f9, $f9, $f6
  add.s $f7, $f7, $f8
  add.s $f7, $f7, $f9
  lwc1  $f8, 0x00($6)
  add.s $f8, $f8, $f7
  swc1  $f8, 0x00($6)
  # the eye's y
  lwc1  $f7, 0x10($5)
  lwc1  $f8, 0x14($5)
  lwc1  $f9, 0x18($5)
  mul.s $f7, $f7, $f4
  mul.s $f8, $f8, $f5
  mul.s $f9, $f9, $f6
  add.s $f7, $f7, $f8
  add.s $f7, $f7, $f9
  lwc1  $f8, 0x04($6)
  add.s $f8, $f8, $f7
  swc1  $f8, 0x04($6)
  # the eye's z
  lwc1  $f7, 0x20($5)
  lwc1  $f8, 0x24($5)
  lwc1  $f9, 0x28($5)
  mul.s $f7, $f7, $f4
  mul.s $f8, $f8, $f5
  mul.s $f9, $f9, $f6
  add.s $f7, $f7, $f8
  add.s $f7, $f7, $f9
  lwc1  $f8, 0x08($6)
  add.s $f8, $f8, $f7
  swc1  $f8, 0x08($6)
  j     0x00157C20
  nop
