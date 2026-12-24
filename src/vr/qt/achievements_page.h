// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later

// PSXR achievements: the VR menu's RetroAchievements rows and the running game's list in Qt
// (vr/shared_menu/menu_online.h): the same words, settings and session (vr/achievements), and three
// of PCSX2's switches that only Qt has. pcsx2-qt shows it as its settings' Achievements page and in
// the setup wizard (without the list).

#pragma once

#include <QtWidgets/QWidget>

#include <memory>
#include <vector>

#include "vr/achievements/achievements.h"

class QCheckBox;
class QLabel;
class QPushButton;
class QTreeWidget;

namespace PSXR::VR::QtUi
{
class AchievementsPage final : public QWidget
{
  Q_OBJECT

public:
  explicit AchievementsPage(bool with_list, QWidget* parent = nullptr);

  // For the tests.
  void Read();
  QPushButton* AccountButton() const { return m_account; }
  QCheckBox* Switch(const char* key) const;
  QTreeWidget* List() const { return m_list; }

protected:
  void showEvent(QShowEvent* event) override;
  void hideEvent(QHideEvent* event) override;

private:
  struct Row
  {
    const char* key;
    bool otherwise;
    const char* tip;
    bool needs_on; // greyed with Achievements off
    QCheckBox* box;
  };

  void AskAccount();
  void timerEvent(QTimerEvent* event) override;

  std::shared_ptr<const Achievements::View> m_view;
  int m_timer = 0;
  QPushButton* m_account = nullptr;
  std::vector<Row> m_rows;
  QLabel* m_game = nullptr;
  QLabel* m_summary = nullptr;
  QTreeWidget* m_list = nullptr;
  QLabel* m_message = nullptr; // what a toast says in the headset
};
}  // namespace PSXR::VR::QtUi
