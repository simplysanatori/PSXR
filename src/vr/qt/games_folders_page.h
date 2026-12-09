// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later

// PSXR: the folders the Games tab lists, in Qt: the store's GameList/Paths and
// GameList/RecursivePaths (one folder a line; PCSX2's own keys, so its INI keeps them), which the
// VR shell scans. Add Folder, Search Subfolders, Remove.

#pragma once

#include <QtWidgets/QWidget>

#include <string>
#include <vector>

#include "vr/settings_store.h"

class QTableWidget;

namespace PSXR::VR::QtUi
{
class StoreBridge;

// The store's keys (the shell lane's Keys::kGameFolders and kGameFoldersRecursive).
inline constexpr const char* GAME_FOLDERS_KEY = "GameList/Paths";
inline constexpr const char* GAME_FOLDERS_RECURSIVE_KEY = "GameList/RecursivePaths";

struct GameFolder
{
  std::string path;
  bool subfolders = false;
  bool operator==(const GameFolder&) const = default;
};

std::vector<GameFolder> ReadGameFolders(const SettingsStore& store);
void WriteGameFolders(SettingsStore& store, const std::vector<GameFolder>& folders);

class GamesFoldersPage final : public QWidget
{
  Q_OBJECT

public:
  explicit GamesFoldersPage(StoreBridge* bridge, QWidget* parent = nullptr);

  // What Add Folder does once a folder is chosen (the tests call it).
  void AddFolder(const std::string& path, bool subfolders);
  void RemoveFolder(const std::string& path);
  void SetSubfolders(const std::string& path, bool on);
  int Count() const;

private:
  void Read();
  void Ask();

  StoreBridge* m_bridge;
  QTableWidget* m_list = nullptr;
  std::vector<GameFolder> m_folders;
};
}  // namespace PSXR::VR::QtUi
