// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "vr/qt/games_folders_page.h"

#include <QtWidgets/QCheckBox>
#include <QtWidgets/QFileDialog>
#include <QtWidgets/QHBoxLayout>
#include <QtWidgets/QHeaderView>
#include <QtWidgets/QPushButton>
#include <QtWidgets/QTableWidget>
#include <QtWidgets/QVBoxLayout>

#include <algorithm>
#include <string_view>

#include "vr/qt/store_bridge.h"
#include "vr/settings_store.h"

namespace PSXR::VR::QtUi
{
namespace
{
std::vector<std::string> Lines(const std::string& text)
{
  std::vector<std::string> out;
  std::string_view rest = text;
  while (!rest.empty())
  {
    const std::size_t end = std::min(rest.find('\n'), rest.size());
    if (end > 0)
      out.emplace_back(rest.substr(0, end));
    rest.remove_prefix(std::min(end + 1, rest.size()));
  }
  return out;
}
}  // namespace

std::vector<GameFolder> ReadGameFolders(const SettingsStore& store)
{
  std::vector<GameFolder> out;
  for (std::string& path : Lines(store.GetString(GAME_FOLDERS_KEY, {})))
    out.push_back({std::move(path), false});
  for (std::string& path : Lines(store.GetString(GAME_FOLDERS_RECURSIVE_KEY, {})))
    out.push_back({std::move(path), true});
  return out;
}

void WriteGameFolders(SettingsStore& store, const std::vector<GameFolder>& folders)
{
  std::string paths;
  std::string recursive;
  for (const GameFolder& folder : folders)
  {
    std::string& to = folder.subfolders ? recursive : paths;
    if (!to.empty())
      to += '\n';
    to += folder.path;
  }
  store.Set(GAME_FOLDERS_KEY, paths);
  store.Set(GAME_FOLDERS_RECURSIVE_KEY, recursive);
}

GamesFoldersPage::GamesFoldersPage(StoreBridge* bridge, QWidget* parent)
    : QWidget(parent), m_bridge(bridge)
{
  auto* outer = new QVBoxLayout(this);
  m_list = new QTableWidget(0, 3, this);
  m_list->horizontalHeader()->setVisible(false);
  m_list->verticalHeader()->setVisible(false);
  m_list->horizontalHeader()->setSectionResizeMode(0, QHeaderView::Stretch);
  m_list->horizontalHeader()->setSectionResizeMode(1, QHeaderView::ResizeToContents);
  m_list->horizontalHeader()->setSectionResizeMode(2, QHeaderView::ResizeToContents);
  m_list->setSelectionMode(QAbstractItemView::NoSelection);
  m_list->setEditTriggers(QAbstractItemView::NoEditTriggers);
  outer->addWidget(m_list, 1);
  auto* add = new QPushButton(QStringLiteral("Add Folder"), this);
  auto* bottom = new QHBoxLayout();
  bottom->addStretch(1);
  bottom->addWidget(add);
  outer->addLayout(bottom);
  connect(add, &QPushButton::clicked, this, [this] { Ask(); });
  connect(m_bridge, &StoreBridge::changed, this, [this](const QString& key) {
    if (key == QLatin1String(GAME_FOLDERS_KEY) || key == QLatin1String(GAME_FOLDERS_RECURSIVE_KEY))
      Read();
  });
  Read();
}

void GamesFoldersPage::Read()
{
  m_folders = ReadGameFolders(m_bridge->Store());
  m_list->setRowCount(static_cast<int>(m_folders.size()));
  for (int i = 0; i < static_cast<int>(m_folders.size()); ++i)
  {
    const GameFolder folder = m_folders[static_cast<std::size_t>(i)];
    auto* item = new QTableWidgetItem(QString::fromStdString(folder.path));
    item->setToolTip(item->text());
    m_list->setItem(i, 0, item);
    auto* sub = new QCheckBox(QStringLiteral("Search Subfolders"), m_list);
    sub->setChecked(folder.subfolders);
    connect(sub, &QCheckBox::toggled, this,
            [this, path = folder.path](bool on) { SetSubfolders(path, on); });
    m_list->setCellWidget(i, 1, sub);
    auto* remove = new QPushButton(QStringLiteral("Remove"), m_list);
    connect(remove, &QPushButton::clicked, this, [this, path = folder.path] { RemoveFolder(path); });
    m_list->setCellWidget(i, 2, remove);
  }
}

void GamesFoldersPage::Ask()
{
  const QString path = QFileDialog::getExistingDirectory(this, QStringLiteral("Add Folder"));
  if (!path.isEmpty())
    AddFolder(path.toStdString(), true);
}

void GamesFoldersPage::AddFolder(const std::string& path, bool subfolders)
{
  std::vector<GameFolder> folders = ReadGameFolders(m_bridge->Store());
  if (std::ranges::any_of(folders, [&](const GameFolder& f) { return f.path == path; }))
    return;
  folders.push_back({path, subfolders});
  // The list follows through the bridge (queued: the checkbox or button that asked is replaced).
  WriteGameFolders(m_bridge->Store(), folders);
}

void GamesFoldersPage::RemoveFolder(const std::string& path)
{
  std::vector<GameFolder> folders = ReadGameFolders(m_bridge->Store());
  std::erase_if(folders, [&](const GameFolder& f) { return f.path == path; });
  // The list follows through the bridge (queued: the checkbox or button that asked is replaced).
  WriteGameFolders(m_bridge->Store(), folders);
}

void GamesFoldersPage::SetSubfolders(const std::string& path, bool on)
{
  std::vector<GameFolder> folders = ReadGameFolders(m_bridge->Store());
  for (GameFolder& folder : folders)
  {
    if (folder.path == path)
      folder.subfolders = on;
  }
  // The list follows through the bridge (queued: the checkbox or button that asked is replaced).
  WriteGameFolders(m_bridge->Store(), folders);
}

int GamesFoldersPage::Count() const
{
  return static_cast<int>(m_folders.size());
}
}  // namespace PSXR::VR::QtUi
