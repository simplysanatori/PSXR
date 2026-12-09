# SPDX-FileCopyrightText: 2026 PSXR contributors
# SPDX-License-Identifier: GPL-3.0-or-later
#
# PSXR mods: the Mods tab (Azahar VR's Cheats, Mods and Textures) and what it downloads and
# applies. The tab's drawing and its bus go into the menu library (the menu draws and works it);
# the service (catalogue, downloads, cheats, packs, disc patches) is psxr_vr_mods.
target_sources(psxr_vr_menu PRIVATE
	mods_bus.h
	mods_draw.cpp
	mods_draw.h
	mods_menu.cpp
	mods_menu.h
	mods_text.cpp
	mods_view.h)
