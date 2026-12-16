// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "vr/qt/edit_controls_page.h"

#include <QtCore/QSignalBlocker>
#include <QtGui/QImage>
#include <QtGui/QPixmap>
#include <QtWidgets/QButtonGroup>
#include <QtWidgets/QComboBox>
#include <QtWidgets/QGridLayout>
#include <QtWidgets/QHBoxLayout>
#include <QtWidgets/QLabel>
#include <QtWidgets/QMenu>
#include <QtWidgets/QPushButton>
#include <QtWidgets/QVBoxLayout>

#include <algorithm>
#include <cstring>

#include "vr/input/controls_edit.h"
#include "frame_xr/menu/md3.h"
#include "vr/padart/pad_art.h"
#include "vr/qt/settings_page.h"
#include "vr/qt/store_bridge.h"
#include "vr/settings_keys.h"

namespace PSXR::VR::QtUi
{
namespace
{
namespace In = PSXR::VR::Input;

QString Text(const std::string& s)
{
  return QString::fromStdString(s);
}

struct Table
{
  In::Profile profile;
  In::PadFamily family;
  const char* name;
};

// docs/CONTROLS.md's headings for the headsets and the pads.
constexpr Table TABLES[] = {
    {In::Profile::Frame, In::PadFamily::DualShock, "Steam Frame: PS1, PS2 and PS3"},
    {In::Profile::Frame, In::PadFamily::Psp, "Steam Frame: PSP"},
    {In::Profile::Quest, In::PadFamily::DualShock, "Meta Quest and Vive XR Elite: PS1, PS2 and PS3"},
    {In::Profile::Quest, In::PadFamily::Psp, "Meta Quest and Vive XR Elite: PSP"},
};

// The drawing's size on the page (dp) and its pixels per dp: the menu's Controls area.
constexpr float PICTURE_W = 704.0f;
constexpr float PICTURE_H = 392.0f;
constexpr float PICTURE_PX = 1.0f;
}  // namespace

EditControlsPage::EditControlsPage(StoreBridge* bridge, QWidget* parent)
    : QWidget(parent), m_bridge(bridge)
{
  auto* outer = new QVBoxLayout(this);

  auto* top = new QHBoxLayout();
  m_table = new QComboBox(this);
  for (const Table& table : TABLES)
    m_table->addItem(QString::fromUtf8(table.name));
  auto* table_label = new QLabel(QStringLiteral("Controllers"), this);
  table_label->setBuddy(m_table);
  top->addWidget(table_label);
  top->addWidget(m_table, 1);

  // Global or Per-Game, as the VR menu's Controls tab.
  m_scope_box = new QWidget(this);
  auto* scope = new QHBoxLayout(m_scope_box);
  scope->setContentsMargins(0, 0, 0, 0);
  scope->setSpacing(0);
  m_scope = new QButtonGroup(m_scope_box);
  int id = 0;
  for (const char* label : {"Global", "Per-Game"})
  {
    auto* button = new QPushButton(QString::fromUtf8(label), m_scope_box);
    button->setCheckable(true);
    scope->addWidget(button);
    m_scope->addButton(button, id++);
  }
  top->addWidget(m_scope_box);
  outer->addLayout(top);

  // Share Buttons: the table's own row.
  m_share = new SettingsPage(bridge, {UI::MenuSection::EditControls}, this);
  outer->addWidget(m_share);

  m_picture = new QLabel(this);
  m_picture->setAlignment(Qt::AlignCenter);
  outer->addWidget(m_picture);

  m_grid_box = new QWidget(this);
  outer->addWidget(m_grid_box);

  auto* reset = new QPushButton(QStringLiteral("Reset to Default"), this);
  auto* bottom = new QHBoxLayout();
  bottom->addStretch(1);
  bottom->addWidget(reset);
  outer->addLayout(bottom);
  outer->addStretch(1);

  connect(m_table, &QComboBox::currentIndexChanged, this, [this](int index) {
    if (index >= 0 && index < static_cast<int>(std::size(TABLES)))
      SetTable(TABLES[index].profile, TABLES[index].family);
  });
  connect(m_scope, &QButtonGroup::idClicked, this, [this](int which) { SetPerGame(which == 1); });
  connect(reset, &QPushButton::clicked, this, [this] { ResetToDefault(); });
  connect(m_bridge, &StoreBridge::changed, this, [this](const QString&) { Read(); });

  Rebuild();
  Read();
}

void EditControlsPage::SetGame(const std::string& game)
{
  m_game = game;
  Read();
}

void EditControlsPage::SetTable(In::Profile profile, In::PadFamily family)
{
  if (profile == m_profile && family == m_family)
    return;
  m_profile = profile;
  m_family = family;
  for (int i = 0; i < static_cast<int>(std::size(TABLES)); ++i)
  {
    if (TABLES[i].profile == profile && TABLES[i].family == family && m_table->currentIndex() != i)
    {
      const QSignalBlocker block(m_table);
      m_table->setCurrentIndex(i);
    }
  }
  Rebuild();
  Read();
}

void EditControlsPage::Rebuild()
{
  qDeleteAll(m_grid_box->findChildren<QWidget*>(Qt::FindDirectChildrenOnly));
  delete m_grid_box->layout();
  m_buttons.clear();
  auto* grid = new QGridLayout(m_grid_box);
  const std::vector<In::PadTarget>& targets = In::GetTargets(m_family);
  // Two columns of controls, each a name and its button.
  const int rows = static_cast<int>((targets.size() + 1) / 2);
  for (std::size_t i = 0; i < targets.size(); ++i)
  {
    const In::PadTarget target = targets[i];
    const int row = static_cast<int>(i) % rows;
    const int column = static_cast<int>(i) / rows * 2;
    auto* name = new QLabel(QString::fromUtf8(In::GetTargetName(m_family, target)), m_grid_box);
    auto* button = new QPushButton(m_grid_box);
    name->setBuddy(button);
    grid->addWidget(name, row, column);
    grid->addWidget(button, row, column + 1);
    connect(button, &QPushButton::clicked, this, [this, target] { OpenMenu(target); });
    m_buttons.emplace_back(target, button);
  }
  grid->setColumnStretch(1, 1);
  grid->setColumnStretch(3, 1);
}

void EditControlsPage::Read()
{
  m_own = !m_game.empty() && In::HasOwnBindings(m_bridge->Store(), m_game);
  m_scope_box->setEnabled(!m_game.empty());
  m_scope_box->setToolTip(m_game.empty() ? QStringLiteral("Per-Game values need a running game.") :
                          m_own          ? QStringLiteral("This game has its own controls.") :
                                           QStringLiteral("These controls are for every game."));
  {
    const QSignalBlocker block(m_scope);
    m_scope->button(m_own ? 1 : 0)->setChecked(true);
  }
  const In::Bindings bindings =
      In::ReadBindings(m_bridge->Store(), m_profile, m_family, m_own ? m_game : std::string())
          .bindings;
  for (const auto& [target, button] : m_buttons)
  {
    const std::string text = In::DescribeBinding(m_profile, m_family, target, bindings[target]);
    button->setText(Text(text));
    button->setToolTip(Text(text));
  }
  DrawPicture(bindings);
}

void EditControlsPage::DrawPicture(const In::Bindings& bindings)
{
  using UI::PadControl;
  const UI::PadKind kind = m_family == In::PadFamily::Psp ? UI::PadKind::Psp : UI::PadKind::DualShock;
  UI::PadLabels labels = UI::DefaultPadLabels(
      kind, m_profile == In::Profile::Quest ? UI::PadProfile::Quest : UI::PadProfile::Frame);
  const auto describe = [&](In::PadTarget t) {
    return In::DescribeBinding(m_profile, m_family, t, bindings[t]);
  };
  const bool psp = kind == UI::PadKind::Psp;
  labels[PadControl::Cross] = describe(In::PadTarget::Cross);
  labels[PadControl::Circle] = describe(In::PadTarget::Circle);
  labels[PadControl::Square] = describe(In::PadTarget::Square);
  labels[PadControl::Triangle] = describe(In::PadTarget::Triangle);
  labels[psp ? PadControl::L : PadControl::L1] = describe(In::PadTarget::L1);
  labels[psp ? PadControl::R : PadControl::R1] = describe(In::PadTarget::R1);
  if (!psp)
  {
    labels[PadControl::L2] = describe(In::PadTarget::L2);
    labels[PadControl::R2] = describe(In::PadTarget::R2);
  }
  labels[PadControl::Select] = describe(In::PadTarget::Select);
  labels[PadControl::Start] = describe(In::PadTarget::Start);

  FrameXr::Menu::Kit kit(PICTURE_PX);
  FrameXr::Menu::Canvas canvas;
  canvas.Init(static_cast<int>(PICTURE_W * PICTURE_PX), static_cast<int>(PICTURE_H * PICTURE_PX));
  kit.Begin(canvas);
  kit.Fill({0.0f, 0.0f, PICTURE_W, PICTURE_H}, 0.0f, FrameXr::Menu::Tok::kSurface);
  UI::DrawPad(&kit, &canvas, {16.0f, 16.0f, PICTURE_W - 16.0f, PICTURE_H - 16.0f}, kind, labels);
  // The canvas keeps premultiplied 0xAABBGGRR.
  QImage image(canvas.w, canvas.h, QImage::Format_RGBA8888_Premultiplied);
  for (int y = 0; y < canvas.h; ++y)
  {
    std::memcpy(image.scanLine(y), canvas.px.data() + static_cast<std::size_t>(y) * canvas.w,
                static_cast<std::size_t>(canvas.w) * 4);
  }
  m_picture->setPixmap(QPixmap::fromImage(image));
}

QPushButton* EditControlsPage::FindButton(In::PadTarget target) const
{
  for (const auto& [t, button] : m_buttons)
  {
    if (t == target)
      return button;
  }
  return nullptr;
}

void EditControlsPage::OpenMenu(In::PadTarget target)
{
  QPushButton* button = FindButton(target);
  if (!button)
    return;
  const In::Bindings bindings =
      In::ReadBindings(m_bridge->Store(), m_profile, m_family, m_own ? m_game : std::string())
          .bindings;
  QMenu menu(this);
  for (const In::Source source : In::GetListenable(m_profile))
  {
    const std::string name = In::GetSourceName(m_profile, source);
    QAction* action = menu.addAction(Text(name));
    action->setCheckable(true);
    action->setChecked(std::ranges::find(bindings[target], source) != bindings[target].end());
    connect(action, &QAction::triggered, this, [this, target, name] { Choose(target, name); });
  }
  menu.exec(button->mapToGlobal(QPoint(0, button->height())));
}

void EditControlsPage::Choose(In::PadTarget target, const std::string& source_name)
{
  const std::optional<In::Source> source = In::FindSource(m_profile, source_name);
  if (!source)
    return;
  SettingsStore& store = m_bridge->Store();
  // The VR menu's editor: the same swap, or with Share Buttons on the same add and take back.
  In::ControlsEdit edit;
  edit.SetShareButtons(store.GetBool(Keys::kShareButtons, Keys::kShareButtonsDefault));
  edit.Begin(m_profile, m_family,
             In::ReadBindings(store, m_profile, m_family, m_own ? m_game : std::string()).bindings);
  edit.Choose(target);
  if (edit.Press(*source) == In::ControlsEdit::Event::Changed && !edit.TakeChanges().empty())
    In::WriteBindings(store, m_profile, m_family, edit.GetBindings(), m_own, m_game);
  Read();
}

void EditControlsPage::ResetToDefault()
{
  In::ResetBindings(m_bridge->Store(), m_profile, m_family, m_own, m_game);
  Read();
}

void EditControlsPage::SetPerGame(bool own)
{
  if (m_game.empty() || own == m_own)
    return;
  In::SetOwnBindings(m_bridge->Store(), own, m_game);
  Read();
}
}  // namespace PSXR::VR::QtUi
