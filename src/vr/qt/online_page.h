// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later

// PSXR online: the VR menu's Online tab in Qt (vr/shared_menu/menu_online.h): the same rows, words
// and session (vr/online), so what one does the other shows. SteamGridDB's key, the RomM server,
// its sign-in and its games, for the mouse and the pad. Nothing here waits for a server: the page
// asks the session how it stands a few times a second while it is shown.

#pragma once

#include <QtWidgets/QWidget>

#include <array>
#include <functional>
#include <string>

#include "vr/online/romm_session.h"

class QButtonGroup;
class QLabel;
class QLineEdit;
class QPushButton;
class QStackedWidget;

namespace PSXR::VR::QtUi
{
class OnlinePage final : public QWidget
{
  Q_OBJECT

public:
  explicit OnlinePage(QWidget* parent = nullptr);

  // For the tests.
  void Read();
  QPushButton* KeyButton() const { return m_key; }
  QPushButton* ServerButton() const { return m_server; }
  QPushButton* GamesButton() const { return m_games; }
  QPushButton* SearchButton() const { return m_search; }
  QPushButton* SignOutButton() const { return m_sign_out; }
  QPushButton* RowButton(int i) const { return m_rows[static_cast<std::size_t>(i)].button; }
  bool OnGames() const;

protected:
  void showEvent(QShowEvent* event) override;
  void hideEvent(QHideEvent* event) override;

private:
  struct Row
  {
    QWidget* box = nullptr;
    QLabel* name = nullptr;
    QPushButton* button = nullptr;
    Online::RomM::Game game;
  };

  QWidget* MakeFirst();
  QWidget* MakeGames();
  void Ask(const char* title, const char* yes, int max, bool secret, std::function<void(const std::string&)> take);
  void ShowGames(bool games);
  void Press(int row);

  Online::RomM::View m_view;
  bool m_has_key = false;
  bool m_was_signed_in = false;
  bool m_read = false;
  int m_timer = 0;

  QStackedWidget* m_stack = nullptr;
  QPushButton* m_key = nullptr;
  QPushButton* m_server = nullptr;
  QLabel* m_server_label = nullptr;
  QLabel* m_games_label = nullptr;
  QPushButton* m_games = nullptr;

  QPushButton* m_back = nullptr;
  QWidget* m_signing = nullptr; // signed out: the code
  QLabel* m_sign_title = nullptr;
  QPushButton* m_sign_in = nullptr;
  QLabel* m_line_name[2] = {};
  QLabel* m_line_value[2] = {};
  QWidget* m_browsing = nullptr; // signed in: the games
  QButtonGroup* m_consoles = nullptr;
  QPushButton* m_search = nullptr;
  QPushButton* m_sign_out = nullptr;
  QLabel* m_none = nullptr;
  std::array<Row, Online::RomM::kPerPage> m_rows;
  QWidget* m_pager = nullptr;
  QPushButton* m_previous = nullptr;
  QPushButton* m_next = nullptr;
  QLabel* m_page = nullptr;
  QLabel* m_message = nullptr; // what a toast says in the headset

  void timerEvent(QTimerEvent* event) override;
};
}  // namespace PSXR::VR::QtUi
