// SPDX-FileCopyrightText: 2002-2026 PCSX2 Dev Team
// SPDX-License-Identifier: GPL-3.0+

#include "GameListModel.h"
#include "QtHost.h"
#include "QtUtils.h"
#ifdef PSXR_DESKTOP
#include "PSXR/PsxrGameList.h"
#endif
#include "common/FileSystem.h"
#include "common/Path.h"
#include "common/StringUtil.h"
#include "fmt/format.h"
#include <QtCore/QDate>
#include <QtCore/QDateTime>
#include <QtCore/QFuture>
#include <QtCore/QFutureWatcher>
#include <QtConcurrent/QtConcurrent>
#include <QtGui/QGuiApplication>
#include <QtGui/QIcon>
#include <QtGui/QPainter>

static constexpr std::array<const char*, GameListModel::Column_Count> s_column_names = {
	{"Type", "Code", "Title", "File Title", "CRC", "Time Played", "Last Played", "Size", "Region", "Compatibility", "Cover", "System"}};

static constexpr int COVER_ART_WIDTH = 350;
static constexpr int COVER_ART_HEIGHT = 512;
static constexpr int COVER_ART_SPACING = 32;

// Scaling these is not a linear transform due to float conversions; add them together here.
static constexpr int SIZE_HINT_WIDTH = COVER_ART_WIDTH + (COVER_ART_SPACING / 2);
static constexpr int SIZE_HINT_HEIGHT = COVER_ART_HEIGHT + (COVER_ART_SPACING / 2);
static constexpr int SIZE_HINT_HEIGHT_TITLES = SIZE_HINT_HEIGHT + COVER_ART_SPACING;

static constexpr int MIN_COVER_CACHE_SIZE = 256;

static QPixmap createPlaceholderImage(const QPixmap& placeholder_pixmap, int width, int height, float scale,
	qreal dpr, const std::string& title)
{
	QPixmap pm(placeholder_pixmap.copy());
	pm.setDevicePixelRatio(dpr);
	if (pm.isNull())
		return QPixmap();

	QtUtils::resizeAndScalePixmap(&pm, width, height, dpr, QtUtils::ScalingMode::Fit, 100);
	QPainter painter;
	if (painter.begin(&pm))
	{
		QFont font;
		font.setPointSize(std::max(static_cast<int>(32.0f * scale), 1));
		painter.setFont(font);
		painter.setPen(Qt::white);

		const QRect text_rc(0, 0, static_cast<int>(static_cast<float>(width)),
			static_cast<int>(static_cast<float>(height)));
		painter.drawText(text_rc, Qt::AlignCenter | Qt::TextWordWrap, QString::fromStdString(title));
		painter.end();
	}

	return pm;
}

std::optional<GameListModel::Column> GameListModel::getColumnIdForName(const std::string_view name)
{
	for (u32 column = 0; column < Column_Count; column++)
	{
		if (name == s_column_names[column])
			return static_cast<Column>(column);
	}

	return std::nullopt;
}

const char* GameListModel::getColumnName(const Column col)
{
	return s_column_names[static_cast<int>(col)];
}

GameListModel::GameListModel(const float cover_scale, const bool show_cover_titles, bool show_full_cover_titles, const qreal dpr, QObject* parent /* = nullptr */)
	: QAbstractTableModel(parent)
	, m_show_titles_for_covers(show_cover_titles)
	, m_show_full_titles_for_covers(show_full_cover_titles)
	, m_dpr{dpr}
{
	loadSettings();
	loadCommonImages();
	setCoverScale(cover_scale);
	setColumnDisplayNames();
}
GameListModel::~GameListModel() = default;

void GameListModel::reloadThemeSpecificImages()
{
	loadThemeSpecificImages();
	refresh();
}

void GameListModel::setCoverScale(float scale)
{
	if (m_cover_scale == scale)
		return;

	m_cover_pixmap_cache.Clear();
	m_cover_scale = scale;
	m_cover_scale_counter.fetch_add(1, std::memory_order_release);
	m_loading_pixmap = QPixmap(getCoverArtWidth(), getCoverArtHeight());
	m_loading_pixmap.fill(QColor(0, 0, 0, 0));

	emit coverScaleChanged();
}

void GameListModel::refreshCovers()
{
	m_cover_pixmap_cache.Clear();
	refresh();
}

void GameListModel::refreshCoverForPath(const std::string& path)
{
	m_cover_pixmap_cache.Remove(path);
	invalidateCoverForPath(path);
}

void GameListModel::updateCacheSize(int width, int height)
{
	// This is a bit conversative, since it doesn't consider padding, but better to be over than under.
	const int cover_width = getCoverArtWidth();
	const int cover_height = getCoverArtHeight();
	const int num_columns = ((width + (cover_width - 1)) / cover_width);
	const int num_rows = ((height + (cover_height - 1)) / cover_height);
	m_cover_pixmap_cache.SetMaxCapacity(static_cast<int>(std::max(num_columns * num_rows, MIN_COVER_CACHE_SIZE)));
}

void GameListModel::setDevicePixelRatio(qreal dpr)
{
	m_dpr = dpr;
	loadCommonImages();
	refreshCovers();
}

void GameListModel::loadOrGenerateCover(const GameList::Entry* ge)
{
	// Why this counter: Every time we change the cover scale, we increment the counter variable. This way if the scale is changed
	// while there's outstanding jobs, the old jobs won't proceed (at the wrong size), or get added into the grid.
	const u32 counter = m_cover_scale_counter.load(std::memory_order_acquire);

	QFuture<QPixmap> future = QtConcurrent::run([this, entry = *ge, counter]() -> QPixmap {
		QPixmap image;

		// Initial check that the scale is unchanged before we run costly image generation.
		if (m_cover_scale_counter.load(std::memory_order_acquire) == counter)
		{
			const std::string cover_path(GameList::GetCoverImagePathForEntry(&entry));
			if (!cover_path.empty())
				image = QPixmap(QString::fromStdString(cover_path));

			// Create placeholder image if no user-provided cover exists.
			if (image.isNull())
			{
				const std::string& title = entry.GetTitle(m_prefer_english_titles);
				image = createPlaceholderImage(m_placeholder_pixmap, getCoverArtWidth(), getCoverArtHeight(), m_cover_scale, m_dpr, title);
			}
			// Create resized image from user-provided cover.
			else
			{
				image.setDevicePixelRatio(m_dpr);
				QtUtils::resizeAndScalePixmap(&image, getCoverArtWidth(), getCoverArtHeight(), m_dpr, QtUtils::ScalingMode::Fit, 100);
			}
		}

		// Final check that scale is unchanged before we send out the produced image.
		return m_cover_scale_counter.load(std::memory_order_acquire) == counter ? image : QPixmap();
	});

	// Context must be 'this' so we run on the UI thread.
	future.then(this, [this, path = ge->path, counter](QPixmap pm) {
		if (m_cover_scale_counter.load(std::memory_order_acquire) != counter)
			return;

		m_cover_pixmap_cache.Insert(std::move(path), std::move(pm));
		invalidateCoverForPath(path);
	});
}

void GameListModel::invalidateCoverForPath(const std::string& path)
{
	// This isn't ideal, but not sure how else we can get the row, when it might change while scanning...
	const auto lock = GameList::GetLock();
	const u32 count = GameList::GetEntryCount();

	for (u32 row = 0; row < count; row++)
	{
		if (GameList::GetEntryByIndex(row)->path == path)
		{
			const QModelIndex mi(index(row, Column_Cover));
			emit dataChanged(mi, mi, {Qt::DecorationRole});
			return;
		}
	}
	for (size_t i = 0; i < m_other_entries.size(); i++)
	{
		if (m_other_entries[i].path == path)
		{
			const QModelIndex mi(index(static_cast<int>(count + i), Column_Cover));
			emit dataChanged(mi, mi, {Qt::DecorationRole});
			return;
		}
	}
}

const GameList::Entry* GameListModel::entryAt(int row) const
{
	const int base = static_cast<int>(GameList::GetEntryCount());
	if (row < 0)
		return nullptr;
	if (row < base)
		return GameList::GetEntryByIndex(row);
	const size_t other = static_cast<size_t>(row - base);
	return other < m_other_entries.size() ? &m_other_entries[other] : nullptr;
}

int GameListModel::systemAt(int row) const
{
	const int base = static_cast<int>(GameList::GetEntryCount());
	if (row >= base && static_cast<size_t>(row - base) < m_other_systems.size())
		return m_other_systems[static_cast<size_t>(row - base)];
	return 1; // PsxrGameList::System::PS2
}

bool GameListModel::isHiddenRow(int row) const
{
#ifdef PSXR_DESKTOP
	if (row < static_cast<int>(GameList::GetEntryCount()))
	{
		const GameList::Entry* e = GameList::GetEntryByIndex(row);
		return e && e->type == GameList::EntryType::PS1Disc;
	}
#endif
	return false;
}

bool GameListModel::hasOtherSystems() const
{
	return !m_other_entries.empty();
}

int GameListModel::getCoverArtWidth() const
{
	return std::max(static_cast<int>(static_cast<float>(COVER_ART_WIDTH) * m_cover_scale), 1);
}

int GameListModel::getCoverArtHeight() const
{
	return std::max(static_cast<int>(static_cast<float>(COVER_ART_HEIGHT) * m_cover_scale), 1);
}

int GameListModel::getCoverArtSpacing() const
{
	return std::max(static_cast<int>(static_cast<float>(COVER_ART_SPACING) * m_cover_scale), 1);
}

int GameListModel::rowCount(const QModelIndex& parent) const
{
	return parent.isValid() ? 0 : static_cast<int>(GameList::GetEntryCount() + m_other_entries.size());
}

int GameListModel::columnCount(const QModelIndex& parent) const
{
	return parent.isValid() ? 0 : Column_Count;
}

QString GameListModel::formatTimespan(const time_t timespan)
{
	// Avoid an extra string conversion over calling QString::fromStdString(GameList::FormatTimespan).
	const u32 hours = static_cast<u32>(timespan / 3600);
	if (hours > 0)
		return qApp->translate("GameList", "%n hours", "", hours);

	const u32 minutes = static_cast<u32>((timespan % 3600) / 60);
	if (minutes > 0)
		return qApp->translate("GameList", "%n minutes", "", minutes);
	else
		return qApp->translate("GameList", "%n seconds", "", static_cast<u32>((timespan % 3600) % 60));
}

QVariant GameListModel::data(const QModelIndex& index, const int role) const
{
	if (!index.isValid())
		return QVariant();

	const int row = index.row();
	if (row < 0 || row >= rowCount())
		return QVariant();

	const auto lock = GameList::GetLock();
	const GameList::Entry* ge = entryAt(row);
	if (!ge)
		return QVariant();

	if (role == SystemRole)
		return systemAt(row);

	// See: https://doc.qt.io/qt-6/qt.html#ItemDataRole-enum
	switch (role)
	{
		case Qt::DisplayRole:
		{
			switch (index.column())
			{
				case Column_Serial:
					return QString::fromStdString(ge->serial);

				case Column_Title:
					return QString::fromStdString(ge->GetTitle(m_prefer_english_titles));

				case Column_FileTitle:
					return QtUtils::StringViewToQString(Path::GetFileTitle(ge->path));

				case Column_CRC:
					return QString::fromStdString(fmt::format("{:08X}", ge->crc));

				case Column_TimePlayed:
					return ge->total_played_time ? formatTimespan(ge->total_played_time) : QVariant();

				case Column_LastPlayed:
					return QString::fromStdString(GameList::FormatTimestamp(ge->last_played_time));

				case Column_Size:
					return QString("%1 MB").arg(static_cast<double>(ge->total_size) / 1048576.0, 0, 'f', 2);

				case Column_Cover:
					return m_show_titles_for_covers ? QString::fromStdString(ge->GetTitle(m_prefer_english_titles)) : QVariant();

#ifdef PSXR_DESKTOP
				case Column_System:
					return QString::fromLatin1(PsxrGameList::SystemName(static_cast<PsxrGameList::System>(systemAt(row))));
#endif

				default:
					return QVariant();
			}
		}

		case Qt::DecorationRole:
		{
			switch (index.column())
			{
				case Column_Type:
#ifdef PSXR_DESKTOP
					if (systemAt(row) == static_cast<int>(PsxrGameList::System::PSP))
						return m_psp_pixmap; // PSXR qt-cores: a handheld, not a disc
#endif
					return m_type_pixmaps[static_cast<u32>(ge->type)];

				case Column_Region:
					return m_region_pixmaps[static_cast<u32>(ge->region)];

				case Column_Compatibility:
					return m_compatibility_pixmaps[static_cast<u32>(
						(static_cast<u32>(ge->compatibility_rating) >= GameList::CompatibilityRatingCount) ?
							GameList::CompatibilityRating::Unknown :
							ge->compatibility_rating)];

				case Column_Cover:
				{
					QPixmap* pm = m_cover_pixmap_cache.Lookup(ge->path);
					if (pm)
						return *pm;

					// Insert the placeholder into the cache so we don't repeatedly queue loading jobs for this game.
					const_cast<GameListModel*>(this)->loadOrGenerateCover(ge);
					return *m_cover_pixmap_cache.Insert(ge->path, m_loading_pixmap);
				}

				default:
					return QVariant();
			}
		}

		case Qt::SizeHintRole:
		{
			switch (index.column())
			{
				case Column_Cover:
				{
					const int cover_width = static_cast<int>(static_cast<float>(SIZE_HINT_WIDTH) * m_cover_scale);
					const int cover_height = static_cast<int>(static_cast<float>(SIZE_HINT_HEIGHT) * m_cover_scale);

					if (m_show_full_titles_for_covers && m_show_titles_for_covers)
					{
						// Find height needed for the longest title at the current font/width
						const int text_width = static_cast<int>(static_cast<float>(COVER_ART_WIDTH) * m_cover_scale);
						QFont font;
						font.setPointSizeF(20.0f * m_cover_scale); 
						const QFontMetrics fm(font);
						int max_text_height = fm.height();
						const auto lock = GameList::GetLock();
						const u32 count = static_cast<u32>(rowCount());
						for (u32 i = 0; i < count; i++)
						{
							const GameList::Entry* entry = entryAt(static_cast<int>(i));
							if (!entry) continue;
							const QString title = QString::fromStdString(entry->GetTitle(m_prefer_english_titles));
							const QRect bound = fm.boundingRect(QRect(0, 0, text_width, 0),
								Qt::TextWordWrap | Qt::AlignHCenter, title);
							max_text_height = std::max(max_text_height, bound.height());
						}
						return QSize(cover_width, cover_height + max_text_height);
					}
					return QSize(cover_width, static_cast<int>(static_cast<float>(m_show_titles_for_covers ? SIZE_HINT_HEIGHT_TITLES : SIZE_HINT_HEIGHT) * m_cover_scale));
				}
				default:
					return QVariant();
			}
		}

		default:
			return QVariant();
	}
}

QVariant GameListModel::headerData(const int section, const Qt::Orientation orientation, const int role) const
{
	if (orientation != Qt::Horizontal || role != Qt::DisplayRole || section < 0 || section >= Column_Count)
		return QVariant();

	return m_column_display_names[section];
}

void GameListModel::refresh()
{
	beginResetModel();
	loadSettings();
	m_other_entries.clear();
	m_other_systems.clear();
#ifdef PSXR_DESKTOP
	for (const PsxrGameList::Game& g : PsxrGameList::Games())
	{
		m_other_entries.push_back(g.entry);
		m_other_systems.push_back(static_cast<int>(g.system));
	}
#endif
	endResetModel();
}

bool GameListModel::titlesLessThan(const int left_row, const int right_row) const
{
	const GameList::Entry* left = entryAt(left_row);
	const GameList::Entry* right = entryAt(right_row);
	if (!left || !right)
		return false;
	return QtHost::LocaleSensitiveCompare(QString::fromStdString(left->GetTitleSort(m_prefer_english_titles)),
				QString::fromStdString(right->GetTitleSort(m_prefer_english_titles))) < 0;
}

bool GameListModel::lessThan(const QModelIndex& left_index, const QModelIndex& right_index, const int column) const
{
	if (!left_index.isValid() || !right_index.isValid())
		return false;

	const int left_row = left_index.row();
	const int right_row = right_index.row();
	const auto lock = GameList::GetLock();
	const GameList::Entry* left = entryAt(left_row);
	const GameList::Entry* right = entryAt(right_row);
	if (!left || !right)
		return false;

	switch (column)
	{
		case Column_Type:
		{
			if (left->type == right->type)
				return titlesLessThan(left_row, right_row);

			return static_cast<int>(left->type) < static_cast<int>(right->type);
		}

		case Column_Serial:
		{
			if (left->serial == right->serial)
				return titlesLessThan(left_row, right_row);

			return (StringUtil::Strcasecmp(left->serial.c_str(), right->serial.c_str()) < 0);
		}

		case Column_Title:
			return titlesLessThan(left_row, right_row);

		case Column_FileTitle:
		{
			const std::string_view file_title_left(Path::GetFileTitle(left->path));
			const std::string_view file_title_right(Path::GetFileTitle(right->path));
			if (file_title_left == file_title_right)
				return titlesLessThan(left_row, right_row);

			const std::size_t smallest = std::min(file_title_left.size(), file_title_right.size());
			return (StringUtil::Strncasecmp(file_title_left.data(), file_title_right.data(), smallest) < 0);
		}

		case Column_Region:
		{
			if (left->region == right->region)
				return titlesLessThan(left_row, right_row);

			return (static_cast<int>(left->region) < static_cast<int>(right->region));
		}

		case Column_Compatibility:
		{
			if (left->compatibility_rating == right->compatibility_rating)
				return titlesLessThan(left_row, right_row);

			return (static_cast<int>(left->compatibility_rating) < static_cast<int>(right->compatibility_rating));
		}

		case Column_Size:
		{
			if (left->total_size == right->total_size)
				return titlesLessThan(left_row, right_row);

			return (left->total_size < right->total_size);
		}

		case Column_CRC:
		{
			if (left->crc == right->crc)
				return titlesLessThan(left_row, right_row);

			return (left->crc < right->crc);
		}

		case Column_TimePlayed:
		{
			if (left->total_played_time == right->total_played_time)
				return titlesLessThan(left_row, right_row);

			return (left->total_played_time < right->total_played_time);
		}

		case Column_LastPlayed:
		{
			if (left->last_played_time == right->last_played_time)
				return titlesLessThan(left_row, right_row);

			return (left->last_played_time < right->last_played_time);
		}

		case Column_System:
		{
			if (systemAt(left_row) == systemAt(right_row))
				return titlesLessThan(left_row, right_row);

			return systemAt(left_row) < systemAt(right_row);
		}

		default:
			return false;
	}
}

void GameListModel::loadSettings()
{
	m_prefer_english_titles = Host::GetBaseBoolSettingValue("UI", "PreferEnglishGameList", false);
}

QIcon GameListModel::getIconForType(const GameList::EntryType type)
{
	switch (type)
	{
		case GameList::EntryType::PS2Disc:
		case GameList::EntryType::PS1Disc:
			return QIcon::fromTheme("disc-2-line");

		case GameList::EntryType::ELF:
		default:
			return QIcon::fromTheme("file-settings-line");
	}
}

QIcon GameListModel::getIconForRegion(const GameList::Region region)
{
	return QIcon(
		QStringLiteral("%1/icons/flags/%2.svg").arg(QtHost::GetResourcesBasePath()).arg(GameList::RegionToFlagFilename(region)));
}

void GameListModel::loadThemeSpecificImages()
{
	for (u32 type = 0; type < static_cast<u32>(GameList::EntryType::Count); type++)
		m_type_pixmaps[type] = getIconForType(static_cast<GameList::EntryType>(type)).pixmap(QSize(24, 24), m_dpr);

	m_psp_pixmap = QIcon::fromTheme("psxr-handheld-line").pixmap(QSize(24, 24), m_dpr); // PSXR qt-cores
	for (u32 region = 0; region < static_cast<u32>(GameList::Region::Count); region++)
		m_region_pixmaps[region] = getIconForRegion(static_cast<GameList::Region>(region)).pixmap(QSize(36, 26), m_dpr);
}

void GameListModel::loadCommonImages()
{
	loadThemeSpecificImages();

	const QString base_path(QtHost::GetResourcesBasePath());
	for (u32 rating = 1; rating < GameList::CompatibilityRatingCount; rating++)
		m_compatibility_pixmaps[rating] = QIcon((QStringLiteral("%1/icons/star-%2.svg").arg(base_path).arg(rating - 1))).pixmap(QSize(88, 16), m_dpr);

	m_placeholder_pixmap.load(QStringLiteral("%1/cover-placeholder.png").arg(base_path));
}

void GameListModel::setColumnDisplayNames()
{
	m_column_display_names[Column_Type] = tr("Type");
	m_column_display_names[Column_Serial] = tr("Code");
	m_column_display_names[Column_Title] = tr("Title");
	m_column_display_names[Column_FileTitle] = tr("File Title");
	m_column_display_names[Column_CRC] = tr("CRC");
	m_column_display_names[Column_TimePlayed] = tr("Time Played");
	m_column_display_names[Column_LastPlayed] = tr("Last Played");
	m_column_display_names[Column_Size] = tr("Size");
	m_column_display_names[Column_Region] = tr("Region");
	m_column_display_names[Column_Compatibility] = tr("Compatibility");
	m_column_display_names[Column_System] = tr("System");
}

#include "moc_GameListModel.cpp"
