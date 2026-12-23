// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later

// PSXR desktop: the VR page of pcsx2-qt's settings window. At the top the window's own rows (Flat,
// Flat 3D, Swap Eyes: owner 2026-12-09) and Immersive Mode; below them the VR menu's tabs
// (Position, Controls with Edit Controls, Settings), each made from the one settings table
// (SettingsPage), bound to the store the VR menu uses. A game's Properties window shows the
// game's own values (Per-Game), without the Flat rows (they are the window's, not a game's).

#pragma once

#include <QtWidgets/QWidget>

#include <functional>
#include <string>
#include <vector>

#include "vr/menu/menu_settings.h"

class QTabWidget;

namespace PSXR::VR::QtUi
{
class EditControlsPage;
class SettingsPage;
class StoreBridge;

class VrPage final : public QWidget
{
  Q_OBJECT

public:
  // `game` empty: the global values; else that game's own (its Properties window).
  VrPage(StoreBridge* bridge, const std::string& game, QWidget* parent = nullptr);

  // What the rows depend on besides the values (the running game's console, the controllers).
  void SetContext(const UI::SettingState& context);
  // The same, asked for again when a setting changes and twice a second: a running game can turn out
  // 2D or 3D (Game Type, or the core's word) while the page is open.
  void Follow(std::function<UI::SettingState()> context);

  // For the tests and the pad sweep.
  QTabWidget* Tabs() const { return m_tabs; }
  const std::vector<SettingsPage*>& Pages() const { return m_pages; }
  EditControlsPage* EditControls() const { return m_edit; }
  // The control of a row on any of the pages, or null.
  QWidget* FindControl(UI::SettingId id) const;
  SettingsPage* PageOf(UI::SettingId id) const;

private:
  StoreBridge* m_bridge = nullptr;
  std::function<UI::SettingState()> m_context;
  UI::SettingState m_last;
  std::string m_game;
  QTabWidget* m_tabs = nullptr;
  std::vector<SettingsPage*> m_pages;
  EditControlsPage* m_edit = nullptr;
};
}  // namespace PSXR::VR::QtUi
