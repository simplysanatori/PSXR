// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later

// PSXR: the running game's texture packs on the Texture Packs page, as the VR menu's Textures has them: a
// checkbox a pack and, with two or more on, Enabled Textures in their order (Azahar VR's citra_qt/
// frame_texture_layers.*). It shows the mods service's model and sends it the menu's commands (vr/mods/
// mods_bus.h), so both show the same. Nothing is shown without a game that has packs.
#pragma once

#include <QtWidgets/QWidget>

#include <cstdint>
#include <string>

class QListWidget;
class QListWidgetItem;
class QPushButton;
class QTimer;

class PsxrTextureLayers final : public QWidget
{
	Q_OBJECT

public:
	/// `serial`: a game's own settings window ("" the page of the running game).
	PsxrTextureLayers(const std::string& serial, QWidget* parent);

private:
	void Refresh();
	void PackChanged(QListWidgetItem* item);
	void LayerChanged(QListWidgetItem* item);
	void MoveSelected(int delta);
	void Selected();

	std::string m_serial;
	uint64_t m_seen = 0;
	bool m_first = true;
	bool m_building = false;
	QTimer* m_timer;
	QWidget* m_box;
	QListWidget* m_packs;
	QWidget* m_order_box;
	QListWidget* m_order;
	QPushButton* m_up;
	QPushButton* m_down;
	QWidget* m_restart;
};
