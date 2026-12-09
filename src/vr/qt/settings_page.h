// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later

// PSXR: the Qt pages made from the VR menu's settings table (vr/menu/menu_settings.h), so names,
// order, choices and tooltips are the same on both. Real Qt widgets that read and write the same
// settings store as the VR menu: a change on either side shows on the other at once (StoreBridge).

#pragma once

#include <QtWidgets/QWidget>

#include <functional>
#include <string>
#include <vector>

#include "vr/menu/menu_settings.h"

class QAbstractButton;
class QButtonGroup;
class QComboBox;
class QLabel;
class QSlider;

namespace PSXR::VR::QtUi
{
class StoreBridge;

// The tabs of the VR menu that are settings, as Qt pages: each a list of its sections' rows.
struct PageInfo
{
  UI::MenuTab tab;
  const char* title;  // the VR menu's rail label
  std::vector<UI::MenuSection> sections;
};
const std::vector<PageInfo>& GetPages();

class SettingsPage final : public QWidget
{
  Q_OBJECT

public:
  // Which of the sections' rows the page has (empty: all of them).
  using RowFilter = std::function<bool(const UI::SettingRow&)>;

  // The rows of `sections`, in the table's order, under each section's name when there are more
  // than one.
  SettingsPage(StoreBridge* bridge, std::vector<UI::MenuSection> sections,
               QWidget* parent = nullptr, RowFilter filter = {});

  // What the rows depend on besides the values: the game (its own values in Per-Game), its
  // console, the headset's controllers (Quest-only rows), what the runtime can do.
  void SetContext(const UI::SettingState& context, const std::string& game);
  const UI::SettingState& State() const { return m_state; }

  // For the tests: the widget of a row (a QAbstractButton, a QButtonGroup's first button, a
  // QComboBox or a QSlider), or null.
  QWidget* FindControl(UI::SettingId id) const;
  QButtonGroup* FindChoices(UI::SettingId id) const;
  bool IsRowShown(UI::SettingId id) const;

private:
  struct Row
  {
    const UI::SettingRow* row = nullptr;
    QLabel* label = nullptr;
    QWidget* box = nullptr;  // the control, or the segments' box
    QAbstractButton* toggle = nullptr;
    QButtonGroup* choices = nullptr;
    QComboBox* combo = nullptr;
    QSlider* slider = nullptr;
    QLabel* value = nullptr;
    std::vector<UI::SettingOption> options;  // those shown now
  };

  void Build();
  void Read();
  void Show(Row& row);
  void Write(const Row& row, double value);
  void OnChanged(const QString& key);

  StoreBridge* m_bridge;
  std::vector<UI::MenuSection> m_sections;
  RowFilter m_filter;
  UI::SettingState m_state;
  std::string m_game;
  std::vector<Row> m_rows;
  bool m_showing = false;
};
}  // namespace PSXR::VR::QtUi
