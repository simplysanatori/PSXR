// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later
// PSXR desktop: Azahar VR's FramePadNav (src/citra_qt/frame_pad_nav.*, 46c7a78ba) for PSXR's Qt
// windows, without its SDL reading and VR-window hooks: the pad's steps come in as NavActions from
// whoever reads the pad (pcsx2-qt's input, or a test).

// Any gamepad moves through the windows (PLAN.md, "Menus: VR and Qt", Azahar's 2026-12-02 sweep
// rules): D-pad to the nearest widget that way (lists, combo boxes, sliders and tab bars their own
// way), a focus ring drawn over the focused widget, A acts (on release: the caller sends Accept
// when A is let go), B back (closes a menu or dialog), X the item's menu, the bumpers change
// tabs, the triggers page and the right stick scrolls, View opens the menu bar.

#pragma once

#include <QtCore/QObject>
#include <QtCore/QPointer>
#include <QtCore/QStringList>

#include <cstdint>

class QWidget;

namespace PSXR::VR::QtUi
{
enum class NavAction : uint8_t
{
  Up,
  Down,
  Left,
  Right,
  Accept,   ///< A, let go
  Back,     ///< B
  Options,  ///< X
  PrevTab,  ///< left bumper
  NextTab,  ///< right bumper
  PageUp,   ///< left trigger
  PageDown, ///< right trigger
  MenuBar,  ///< View
};

class PadNav final : public QObject
{
public:
  /// `main_window`: the window the pad works in when no other is in front.
  explicit PadNav(QWidget* main_window, QObject* parent = nullptr);
  ~PadNav() override;

  /// One step in the window the pad works in now.
  void Apply(NavAction action);
  /// The right stick: scrolls the focused page `stick` (-1..1, up positive) for `dt_s`.
  void ScrollBy(float stick, float dt_s);
  /// That window: an open menu, else a modal dialog, else the active window, else the main one.
  QWidget* Target() const;
  /// The ring around the focus (for the tests): null or hidden when none shows.
  QWidget* Ring() const { return m_ring; }

  /// The sweep (pad_sweep.h): how many of `window`'s controls that take focus the D-pad reaches
  /// from its focus (or its first control); `missed` names the others.
  static int Reachable(QWidget* window, int* total, QStringList* missed);

protected:
  bool eventFilter(QObject* object, QEvent* event) override;

private:
  void UpdateRing();
  void Key(QWidget* window, int key, Qt::KeyboardModifiers mods = Qt::NoModifier);
  void Move(QWidget* window, QWidget* focus, NavAction action);
  void Accept(QWidget* window, QWidget* focus);
  void Options(QWidget* focus);
  void ChangeTab(QWidget* window, QWidget* focus, int step);
  void Page(QWidget* window, QWidget* focus, int step);
  void OpenMenuBar(QWidget* window);
  void Back(QWidget* window);

  QPointer<QWidget> main;
  QPointer<QWidget> ring;
  QWidget* m_ring = nullptr;
  bool ring_wanted = false; ///< since the pad's last step; a click hides it
  bool active = true;
  float scroll_rest = 0.0f;
};
}  // namespace PSXR::VR::QtUi
