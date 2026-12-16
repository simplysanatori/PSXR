// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later
// PSXR display: Azahar VR's FramePadKeyboard (src/citra_qt/frame_pad_keyboard.*, release/v1.6.0-rc3
// c00087c07): typing with a gamepad. A pressed on a text field (PadNav) opens this key grid over
// the window: the D-pad moves between the keys, A types one, OK puts the text in the field, B
// leaves it as it was. PCSX2's Search, a game folder, a cheat's name.

#pragma once

#include <QtWidgets/QDialog>

#include <vector>

class QLineEdit;
class QPushButton;

namespace PSXR::VR::QtUi
{
class PadKeyboard : public QDialog
{
  Q_OBJECT

public:
  /// Opens over `field`'s window (modal, no event loop of its own) and, on OK, sets its text.
  static void Edit(QLineEdit* field);

private:
  explicit PadKeyboard(QLineEdit* field);

  void Type(const QString& key);
  void SetShift(bool on);

  QLineEdit* text = nullptr;
  QPushButton* shift = nullptr;
  std::vector<QPushButton*> letters;
  bool shifted = false;
};
}  // namespace PSXR::VR::QtUi
