// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "PSXR/PsxrTextureLayers.h"

#include "vr/mods/mods_bus.h"
#include "vr/mods/mods_service.h"

#include <QtCore/QTimer>
#include <QtWidgets/QHBoxLayout>
#include <QtWidgets/QLabel>
#include <QtWidgets/QListWidget>
#include <QtWidgets/QPushButton>
#include <QtWidgets/QVBoxLayout>

#include <algorithm>

namespace Mods = PSXR::VR::Mods;

namespace
{
	constexpr int ID_ROLE = Qt::UserRole;

	QLabel* Subheader(const QString& text)
	{
		QLabel* label = new QLabel(text);
		QFont font = label->font();
		font.setBold(true);
		label->setFont(font);
		return label;
	}

	/// Tall enough for its rows (six at most), no taller.
	void FitRows(QListWidget* list)
	{
		const int row = std::max(list->sizeHintForRow(0), list->fontMetrics().height() + 6);
		list->setFixedHeight(row * std::clamp(list->count(), 1, 6) + 2 * list->frameWidth() + 2);
	}
} // namespace

PsxrTextureLayers::PsxrTextureLayers(const std::string& serial, QWidget* parent)
	: QWidget(parent)
	, m_serial(serial)
{
	setObjectName(QStringLiteral("psxrTextureLayers"));
	QVBoxLayout* outer = new QVBoxLayout(this);
	outer->setContentsMargins(0, 0, 0, 0);
	m_box = new QWidget(this);
	outer->addWidget(m_box);
	QVBoxLayout* column = new QVBoxLayout(m_box);
	column->setContentsMargins(0, 0, 0, 8);
	column->addWidget(Subheader(tr("Texture Packs")));
	m_packs = new QListWidget(m_box);
	m_packs->setObjectName(QStringLiteral("psxrTexturePacks"));
	column->addWidget(m_packs);

	m_order_box = new QWidget(m_box);
	QVBoxLayout* order_column = new QVBoxLayout(m_order_box);
	order_column->setContentsMargins(0, 8, 0, 0);
	order_column->addWidget(Subheader(tr("Enabled Textures")));
	QHBoxLayout* row = new QHBoxLayout;
	m_order = new QListWidget(m_order_box);
	m_order->setObjectName(QStringLiteral("psxrEnabledTextures"));
	row->addWidget(m_order, 1);
	QVBoxLayout* side = new QVBoxLayout;
	m_up = new QPushButton(tr("Move Up"), m_order_box);
	m_up->setObjectName(QStringLiteral("psxrLayerUp"));
	m_down = new QPushButton(tr("Move Down"), m_order_box);
	m_down->setObjectName(QStringLiteral("psxrLayerDown"));
	side->addWidget(m_up);
	side->addWidget(m_down);
	side->addStretch(1);
	row->addLayout(side);
	order_column->addLayout(row);
	order_column->addWidget(new QLabel(tr("Texture Conflicts: Higher in the List Takes Priority")));
	column->addWidget(m_order_box);
	m_restart = new QLabel(tr("Restart the Game to Apply"));
	column->addWidget(m_restart);

	connect(m_packs, &QListWidget::itemChanged, this, &PsxrTextureLayers::PackChanged);
	connect(m_order, &QListWidget::itemChanged, this, &PsxrTextureLayers::LayerChanged);
	connect(m_order, &QListWidget::itemSelectionChanged, this, &PsxrTextureLayers::Selected);
	connect(m_up, &QPushButton::clicked, this, [this]() { MoveSelected(-1); });
	connect(m_down, &QPushButton::clicked, this, [this]() { MoveSelected(1); });
	m_timer = new QTimer(this);
	connect(m_timer, &QTimer::timeout, this, &PsxrTextureLayers::Refresh);
	m_timer->start(250);
	Refresh();
}

void PsxrTextureLayers::Refresh()
{
	const uint64_t serial = Mods::TheBus().Serial();
	if (!m_first && serial == m_seen)
		return;
	m_first = false;
	m_seen = serial;
	Mods::Menu::ModsTabModel model;
	Mods::TabCaps caps;
	Mods::TheBus().Read(&model, &caps);
	const Mods::Menu::TexturesModel& t = model.textures;
	const bool mine = m_serial.empty() || Mods::CurrentGame().key == m_serial;
	const bool shown = mine && caps.game && caps.textures && !t.packs.empty();
	m_box->setVisible(shown);

	m_building = true;
	m_packs->clear();
	const int selected = m_order->currentRow();
	m_order->clear();
	if (shown)
	{
		for (const auto& p : t.packs)
		{
			QListWidgetItem* item = new QListWidgetItem(QString::fromStdString(p.name), m_packs);
			item->setData(ID_ROLE, QString::fromStdString(p.id));
			item->setToolTip(QString::fromStdString(p.id));
			item->setFlags(item->flags() | Qt::ItemIsUserCheckable);
			item->setCheckState(p.active ? Qt::Checked : Qt::Unchecked);
		}
		FitRows(m_packs);
		for (const auto& r : t.layers)
		{
			QListWidgetItem* item = new QListWidgetItem(
				QString::fromStdString(r.detail.empty() ? r.name : r.name + "  \xC2\xB7  " + r.detail), m_order);
			if (r.value >= 0)
			{
				item->setFlags(item->flags() | Qt::ItemIsUserCheckable);
				item->setCheckState(r.value == 2 ? Qt::Checked : (r.value == 1 ? Qt::PartiallyChecked : Qt::Unchecked));
			}
		}
		FitRows(m_order);
		if (selected >= 0 && selected < m_order->count())
			m_order->setCurrentRow(selected);
	}
	m_order_box->setVisible(shown && !t.layers.empty());
	m_restart->setVisible(shown && t.needs_restart);
	m_building = false;
	Selected();
}

void PsxrTextureLayers::PackChanged(QListWidgetItem* item)
{
	if (m_building)
		return;
	Mods::TheBus().Send({Mods::Command::SelectTexturePack, item->data(ID_ROLE).toString().toStdString(),
		item->checkState() == Qt::Checked ? 1 : 0});
}

void PsxrTextureLayers::LayerChanged(QListWidgetItem* item)
{
	if (!m_building)
		Mods::TheBus().Send({Mods::Command::TextureLayer, {}, m_order->row(item)});
}

void PsxrTextureLayers::MoveSelected(int delta)
{
	const int row = m_order->currentRow();
	if (row < 0 || row + delta < 0 || row + delta >= m_order->count())
		return;
	Mods::TheBus().Send({Mods::Command::MoveTextureLayer, delta < 0 ? "up" : "down", row});
	m_order->setCurrentRow(row + delta); // the row goes with the selection once the service has moved it
}

void PsxrTextureLayers::Selected()
{
	const int row = m_order->currentRow();
	m_up->setEnabled(row > 0);
	m_down->setEnabled(row >= 0 && row + 1 < m_order->count());
}
