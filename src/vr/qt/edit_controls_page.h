// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later

// PSXR: Edit Controls in Qt, on the same bindings (vr/input/bindings.h) and the same editor
// (vr/input/controls_edit.h, Share Buttons included) as the VR menu's. On the desktop there is no
// headset to press a button on, so each control's button opens a menu of the headset's buttons;
// choosing one is the press.

#pragma once

#include <QtWidgets/QWidget>

#include <string>
#include <vector>

#include "vr/input/bindings.h"

class QButtonGroup;
class QComboBox;
class QLabel;
class QPushButton;

namespace PSXR::VR::QtUi
{
class SettingsPage;
class StoreBridge;

class EditControlsPage final : public QWidget
{
  Q_OBJECT

public:
  explicit EditControlsPage(StoreBridge* bridge, QWidget* parent = nullptr);

  // The game whose own controls Per-Game edits (empty: none, Global only).
  void SetGame(const std::string& game);
  // Which table is shown: the headset's controllers and the pad.
  void SetTable(Input::Profile profile, Input::PadFamily family);
  Input::Profile GetProfile() const { return m_profile; }
  Input::PadFamily GetFamily() const { return m_family; }
  bool IsPerGame() const { return m_own; }

  // For the tests and the pad: the button of a control, and a press of one of the headset's
  // buttons for it (what its menu does).
  QPushButton* FindButton(Input::PadTarget target) const;
  void Choose(Input::PadTarget target, const std::string& source_name);
  void ResetToDefault();
  void SetPerGame(bool own);

private:
  void Rebuild();
  void Read();
  void OpenMenu(Input::PadTarget target);
  void DrawPicture(const Input::Bindings& bindings);

  StoreBridge* m_bridge;
  std::string m_game;
  Input::Profile m_profile = Input::Profile::Frame;
  Input::PadFamily m_family = Input::PadFamily::DualShock;
  bool m_own = false;

  QComboBox* m_table = nullptr;
  QButtonGroup* m_scope = nullptr;
  QWidget* m_scope_box = nullptr;
  SettingsPage* m_share = nullptr;
  QLabel* m_picture = nullptr;
  QWidget* m_grid_box = nullptr;
  std::vector<std::pair<Input::PadTarget, QPushButton*>> m_buttons;
};
}  // namespace PSXR::VR::QtUi
