// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "vr/qt/vr_page.h"

#include <QtCore/QTimer>
#include <QtWidgets/QScrollArea>
#include <QtWidgets/QTabWidget>
#include <QtWidgets/QVBoxLayout>

#include "vr/online/online_words.h"
#include "vr/online/romm_session.h"
#include "vr/qt/edit_controls_page.h"
#include "vr/qt/online_page.h"
#include "vr/qt/settings_page.h"
#include "vr/qt/store_bridge.h"

namespace PSXR::VR::QtUi
{
namespace
{
using namespace PSXR::VR::UI;

QScrollArea* Scrolled(QWidget* inner, QWidget* parent)
{
  auto* area = new QScrollArea(parent);
  area->setWidgetResizable(true);
  area->setFrameShape(QFrame::NoFrame);
  area->setWidget(inner);
  return area;
}
}  // namespace

VrPage::VrPage(StoreBridge* bridge, const std::string& game, QWidget* parent)
    : QWidget(parent), m_bridge(bridge), m_game(game)
{
  auto* layout = new QVBoxLayout(this);
  layout->setContentsMargins(0, 0, 0, 0);

  // The window's own rows first (owner 2026-12-09): Flat, then Immersive Mode.
  if (game.empty())
  {
    auto* flat = new SettingsPage(bridge, {MenuSection::Desktop}, this);
    flat->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Maximum);
    m_pages.push_back(flat);
    layout->addWidget(flat);
  }
  auto* immersive = new SettingsPage(bridge, {MenuSection::Immersive}, this,
                                     [](const SettingRow& row) { return row.id == SettingId::ImmersiveMode; });
  immersive->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Maximum);
  m_pages.push_back(immersive);
  layout->addWidget(immersive);

  // The VR menu's tabs, its rail's names and order (settings_page.cpp GetPages).
  m_tabs = new QTabWidget(this);
  for (const PageInfo& info : GetPages())
  {
    auto* page = new SettingsPage(bridge, info.sections, nullptr,
                                  [](const SettingRow& row) { return row.id != SettingId::ImmersiveMode; });
    m_pages.push_back(page);
    QWidget* tab = page;
    if (info.tab == MenuTab::Controls)
    {
      // Edit Controls under the Buttons rows, as the VR menu's Controls tab.
      tab = new QWidget();
      auto* column = new QVBoxLayout(tab);
      column->addWidget(page);
      m_edit = new EditControlsPage(bridge, tab);
      if (!game.empty())
      {
        m_edit->SetGame(game);
        m_edit->SetPerGame(true);
      }
      column->addWidget(m_edit);
      column->addStretch(1);
    }
    m_tabs->addTab(Scrolled(tab, m_tabs), QString::fromUtf8(info.title));
  }
  // PSXR online: the VR menu's Online tab; the logins are the player's, not a game's.
  if (game.empty() && Online::RomM::Running())
    m_tabs->addTab(Scrolled(new OnlinePage(), m_tabs), QString::fromUtf8(Online::Words::kOnline));
  layout->addWidget(m_tabs, 1);
  SetContext({});
}

void VrPage::SetContext(const SettingState& context)
{
  SettingState state = context;
  state.scope = m_game.empty() ? Scope::Global : Scope::PerGame;
  for (SettingsPage* page : m_pages)
    page->SetContext(state, m_game);
}

void VrPage::Follow(std::function<SettingState()> context)
{
  m_context = std::move(context);
  const auto look = [this] {
    SettingState now = m_context();
    if (now == m_last)
      return;
    m_last = now;
    SetContext(now);
  };
  look();
  connect(m_bridge, &StoreBridge::changed, this, look);
  auto* timer = new QTimer(this);
  connect(timer, &QTimer::timeout, this, look);
  timer->start(500);
}

QWidget* VrPage::FindControl(SettingId id) const
{
  const SettingsPage* page = PageOf(id);
  return page ? page->FindControl(id) : nullptr;
}

SettingsPage* VrPage::PageOf(SettingId id) const
{
  for (SettingsPage* page : m_pages)
  {
    if (page->FindControl(id))
      return page;
  }
  return nullptr;
}
}  // namespace PSXR::VR::QtUi
