// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "vr/qt/settings_page.h"

#include <QtCore/QSignalBlocker>
#include <QtWidgets/QButtonGroup>
#include <QtWidgets/QCheckBox>
#include <QtWidgets/QComboBox>
#include <QtWidgets/QGridLayout>
#include <QtWidgets/QHBoxLayout>
#include <QtWidgets/QLabel>
#include <QtWidgets/QPushButton>
#include <QtWidgets/QSlider>
#include <QtWidgets/QVBoxLayout>

#include <algorithm>
#include <cmath>

#include "vr/qt/store_bridge.h"

namespace PSXR::VR::QtUi
{
namespace
{
using namespace PSXR::VR::UI;

QString Text(const std::string& s)
{
  return QString::fromStdString(s);
}

// Slider positions: its stops, or its steps.
int Positions(const SettingRow& row)
{
  if (!row.options.empty())
    return static_cast<int>(row.options.size());
  return row.step > 0.0 ? static_cast<int>(std::lround((row.maximum - row.minimum) / row.step)) + 1 :
                          101;
}
}  // namespace

const std::vector<PageInfo>& GetPages()
{
  // The VR menu's rail labels and order (vr_menu.cpp AddRail); Main and Games are not settings.
  static const std::vector<PageInfo> pages = {
      {MenuTab::Position, "Position", {MenuSection::Screen}},
      {MenuTab::Controls, "Controls", {MenuSection::Buttons}},
      {MenuTab::Stats, "Stats", {MenuSection::Stats}}, // PSXR next-rows: Azahar's Stats tab rows
      {MenuTab::Settings, "Settings", SectionsOf(MenuTab::Settings)},
  };
  return pages;
}

SettingsPage::SettingsPage(StoreBridge* bridge, std::vector<MenuSection> sections, QWidget* parent,
                           RowFilter filter)
    : QWidget(parent), m_bridge(bridge), m_sections(std::move(sections)), m_filter(std::move(filter))
{
  Build();
  Read();
  connect(m_bridge, &StoreBridge::changed, this, &SettingsPage::OnChanged);
}

void SettingsPage::SetContext(const SettingState& context, const std::string& game)
{
  m_state = context;
  m_game = game;
  m_state.has_game = !game.empty();
  Read();
}

void SettingsPage::Build()
{
  auto* outer = new QVBoxLayout(this);
  for (const MenuSection section : m_sections)
  {
    // A section with no rows here (Immersive Mode on the VR page's top) gets no heading either.
    const bool any = std::ranges::any_of(GetSettingRows(), [&](const SettingRow& r) {
      return r.section == section && r.kind != RowKind::Header && (!m_filter || m_filter(r));
    });
    if (!any)
      continue;
    if (m_sections.size() > 1)
    {
      auto* heading = new QLabel(QString::fromUtf8(SectionName(section)), this);
      QFont font = heading->font();
      font.setBold(true);
      heading->setFont(font);
      outer->addWidget(heading);
    }
    auto* grid = new QGridLayout();
    grid->setColumnStretch(1, 1);
    outer->addLayout(grid);
    int line = 0;
    for (const SettingRow& setting : GetSettingRows())
    {
      // PSXR frame gen: an action row with nothing stored (Import Lossless.dll) is the VR menu's
      // only for now (a Qt file dialog is not wired yet).
      if (setting.section != section || setting.kind == RowKind::Header || setting.key.empty() ||
          (m_filter && !m_filter(setting)))
        continue;
      Row row;
      row.row = &setting;
      row.label = new QLabel(Text(setting.label), this);
      row.label->setToolTip(Text(setting.tooltip));
      switch (setting.kind)
      {
      case RowKind::Switch:
      {
        auto* box = new QCheckBox(this);
        box->setAccessibleName(Text(setting.label));
        row.toggle = box;
        row.box = box;
        const SettingId id = setting.id;
        connect(box, &QCheckBox::toggled, this, [this, id](bool on) {
          if (m_showing)
            return;
          const auto it = std::ranges::find(m_rows, id, [](const Row& r) { return r.row->id; });
          Write(*it, on ? 1.0 : 0.0);
        });
        break;
      }
      case RowKind::Segmented:
      {
        // A row of buttons, one of them pressed: the VR menu's segmented button.
        auto* box = new QWidget(this);
        auto* buttons = new QHBoxLayout(box);
        buttons->setContentsMargins(0, 0, 0, 0);
        buttons->setSpacing(0);
        row.choices = new QButtonGroup(box);
        row.choices->setExclusive(true);
        for (std::size_t i = 0; i < setting.options.size(); ++i)
        {
          auto* button = new QPushButton(Text(setting.options[i].label), box);
          button->setCheckable(true);
          button->setFocusPolicy(Qt::StrongFocus);
          buttons->addWidget(button);
          row.choices->addButton(button, static_cast<int>(i));
        }
        buttons->addStretch(1);
        row.box = box;
        const SettingId id = setting.id;
        connect(row.choices, &QButtonGroup::idClicked, this, [this, id](int option) {
          if (m_showing)
            return;
          const auto it = std::ranges::find(m_rows, id, [](const Row& r) { return r.row->id; });
          if (option >= 0 && option < static_cast<int>(it->row->options.size()))
            Write(*it, it->row->options[static_cast<std::size_t>(option)].value);
        });
        break;
      }
      case RowKind::Dropdown:
      {
        row.combo = new QComboBox(this);
        for (const SettingOption& option : setting.options)
          row.combo->addItem(Text(option.label), option.value);
        row.box = row.combo;
        const SettingId id = setting.id;
        connect(row.combo, &QComboBox::activated, this, [this, id](int index) {
          const auto it = std::ranges::find(m_rows, id, [](const Row& r) { return r.row->id; });
          Write(*it, it->combo->itemData(index).toDouble());
        });
        break;
      }
      case RowKind::Slider:
      {
        auto* box = new QWidget(this);
        auto* layout = new QHBoxLayout(box);
        layout->setContentsMargins(0, 0, 0, 0);
        row.slider = new QSlider(Qt::Horizontal, box);
        row.slider->setRange(0, Positions(setting) - 1);
        row.slider->setPageStep(1);
        row.value = new QLabel(box);
        row.value->setMinimumWidth(row.value->fontMetrics().horizontalAdvance(QStringLiteral("00.0 m")));
        layout->addWidget(row.slider, 1);
        layout->addWidget(row.value);
        row.box = box;
        const SettingId id = setting.id;
        connect(row.slider, &QSlider::valueChanged, this, [this, id](int position) {
          if (m_showing)
            return;
          const auto it = std::ranges::find(m_rows, id, [](const Row& r) { return r.row->id; });
          const int n = Positions(*it->row);
          const float t = n > 1 ? static_cast<float>(position) / static_cast<float>(n - 1) : 0.0f;
          Write(*it, SliderValue(*it->row, t));
        });
        break;
      }
      case RowKind::Header:
        break;
      }
      row.label->setBuddy(row.box);
      grid->addWidget(row.label, line, 0);
      grid->addWidget(row.box, line, 1);
      ++line;
      m_rows.push_back(row);
    }
  }
  outer->addStretch(1);
}

void SettingsPage::Read()
{
  m_state.values = ReadSettings(m_bridge->Store(), m_state.has_game ? m_game : std::string());
  for (Row& row : m_rows)
    Show(row);
}

void SettingsPage::Show(Row& row)
{
  m_showing = true;
  const SettingRow& setting = *row.row;
  const bool shown = IsShown(setting, m_state);
  row.label->setVisible(shown);
  row.box->setVisible(shown);
  const Lock lock = GetLock(setting, m_state);
  row.box->setEnabled(lock == Lock::None);
  row.box->setToolTip(Text(lock == Lock::None ? setting.tooltip : ExplainLock(lock)));
  const double value = m_state.Get(setting.id);
  row.options = GetOptions(setting, m_state);
  if (row.toggle)
  {
    const QSignalBlocker block(row.toggle);
    row.toggle->setChecked(value != 0.0);
  }
  if (row.choices)
  {
    const QSignalBlocker block(row.choices);
    for (std::size_t i = 0; i < setting.options.size(); ++i)
    {
      QAbstractButton* button = row.choices->button(static_cast<int>(i));
      const SettingOption& option = setting.options[i];
      // Only the choices there are now (Passthrough where the runtime has it), with their own
      // tooltip where they have one.
      const int now = FindOption(row.options, option.value);
      button->setVisible(now >= 0);
      const std::string tip =
          now >= 0 && !row.options[static_cast<std::size_t>(now)].tooltip.empty() ?
              row.options[static_cast<std::size_t>(now)].tooltip :
              (lock == Lock::None ? setting.tooltip : ExplainLock(lock));
      button->setToolTip(Text(tip));
      const QSignalBlocker block_button(button);
      button->setChecked(std::abs(option.value - value) < 1e-6);
    }
  }
  if (row.combo)
  {
    const QSignalBlocker block(row.combo);
    row.combo->setCurrentIndex(FindOption(setting.options, value));
  }
  if (row.slider)
  {
    const QSignalBlocker block(row.slider);
    const int n = Positions(setting);
    row.slider->setValue(static_cast<int>(std::lround(SliderFraction(setting, value) * (n - 1))));
    row.value->setText(Text(FormatValue(setting, value)));
  }
  m_showing = false;
}

void SettingsPage::Write(const Row& row, double value)
{
  // As the VR menu: a row that is the same for every game is written as that.
  const Scope scope = row.row->scope == Scope::Global ? Scope::Global : m_state.scope;
  WriteSetting(m_bridge->Store(), row.row->id, value, scope, m_game);
  // The store's change comes back through the bridge; the other rows (Key Colour under Chroma
  // Key) follow then.
  Read();
}

void SettingsPage::OnChanged(const QString&)
{
  Read();
}

QWidget* SettingsPage::FindControl(SettingId id) const
{
  for (const Row& row : m_rows)
  {
    if (row.row->id != id)
      continue;
    if (row.toggle)
      return row.toggle;
    if (row.choices)
      return row.choices->button(0);
    if (row.combo)
      return row.combo;
    return row.slider;
  }
  return nullptr;
}

QButtonGroup* SettingsPage::FindChoices(SettingId id) const
{
  for (const Row& row : m_rows)
  {
    if (row.row->id == id)
      return row.choices;
  }
  return nullptr;
}

bool SettingsPage::IsRowShown(SettingId id) const
{
  for (const Row& row : m_rows)
  {
    if (row.row->id == id)
      return IsShown(*row.row, m_state);
  }
  return false;
}
}  // namespace PSXR::VR::QtUi
