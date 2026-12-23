// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later

// PSXR: a texture pack's parts and their order, as the VR menu's Customize page left them
// (src/vr/mods/pack_parts.cpp writes the list), and the packs of a game that are on together, as its
// Enabled Textures list left them (src/vr/mods/pack_layers.cpp). The same file is in the PS1 core
// (src/core/psxr_texture_parts.h) and the PSP core (GPU/Common/PsxrTextureParts.h). Standard library only.
//
// <pack>/.psxr-parts: a first line kHeader, then one line a part, the top one first: "+" (on) or "-"
// (off) and the part's folder from the pack's own. The first file read for a texture is the one used, so
// the files go in the parts' order, those of a part that is off not at all, and files outside every part
// last. A pack without the list loads as it always has.
//
// <textures>/.psxr-packs/<GAME>/.psxr-layers, only while two or more packs of the game are on: a first line
// kPacksHeader, then "=" and a pack's folder (from this one, or a full path) for each pack, then the parts of
// all of them, the top one first: "+" or "-", the pack's number (from 0), a space and the part's folder ("" the
// pack's files outside every part). <textures>/<GAME> still points at the top pack; a list without the pack it
// points at is old and isn't used.

#pragma once

#include <algorithm>
#include <cctype>
#include <cstddef>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <limits>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace PsxrTextureParts
{
	constexpr const char* kFile = ".psxr-parts";
	constexpr const char* kHeader = "psxr-parts 1";
	constexpr const char* kPacksFile = ".psxr-layers";
	constexpr const char* kPacksHeader = "psxr-layers 1";

	/// Explorer's order, which PCSX2 finds files in on Windows: case ignored (NTFS compares upper case), a
	/// folder's contents straight after its name.
	inline bool InWindowsOrder(std::string_view a, std::string_view b)
	{
		const auto key = [](char c) {
			const unsigned char u = static_cast<unsigned char>(c);
			return (c == '/' || c == '\\') ? 0 : ((u >= 'a' && u <= 'z') ? u - 'a' + 'A' : u) + 1;
		};
		const std::size_t n = std::min(a.size(), b.size());
		for (std::size_t i = 0; i < n; i++)
		{
			const int ka = key(a[i]), kb = key(b[i]);
			if (ka != kb)
				return ka < kb;
		}
		return a.size() < b.size();
	}

	class Packs;

	class List
	{
		friend class Packs;

	public:
		/// The list of the pack at `dir`; empty when there is none.
		static List Read(const std::string& dir)
		{
			List l;
			std::ifstream in(dir + "/" + kFile, std::ios::binary);
			std::string line;
			if (!in || !std::getline(in, line) || Trim(line) != kHeader)
				return l;
			while (std::getline(in, line))
			{
				const std::string_view t = Trim(line);
				if (t.size() < 2 || (t[0] != '+' && t[0] != '-'))
					continue;
				const std::size_t rank = l.m_parts.size();
				l.m_parts.emplace(std::string(t.substr(1)), t[0] == '+' ? std::optional<std::size_t>(rank) : std::nullopt);
			}
			return l;
		}

		bool Empty() const { return m_parts.empty(); }

		/// The same list for a core that finds a pack's files whatever their case (PPSSPP).
		void IgnoreCase()
		{
			std::map<std::string, std::optional<std::size_t>, std::less<>> parts;
			for (const auto& [part, rank] : m_parts)
				parts.emplace(Lower(part), rank);
			m_parts = std::move(parts);
			m_ignore_case = true;
		}

		/// A file's place by its path from the pack's folder: its part's, last outside every part; nullopt: its
		/// part is off.
		std::optional<std::size_t> Rank(std::string_view path) const
		{
			std::string p(path);
			std::replace(p.begin(), p.end(), '\\', '/');
			if (m_ignore_case)
				p = Lower(p);
			for (std::size_t at = p.rfind('/'); at != std::string::npos && at > 0; at = p.rfind('/', at - 1))
			{
				const auto it = m_parts.find(std::string_view(p).substr(0, at));
				if (it != m_parts.end())
					return it->second;
			}
			return m_outside;
		}

		/// The files (path_of: their full paths, under `dir`) in the list's order; each part's keep theirs.
		template <typename T, typename PathOf>
		void Apply(const std::string& dir, std::vector<T>& files, PathOf path_of) const
		{
			if (Empty())
				return;
			std::vector<std::pair<std::size_t, T>> keep;
			keep.reserve(files.size());
			for (T& f : files)
			{
				std::string_view path = path_of(f);
				path.remove_prefix(std::min(path.size(), dir.size()));
				while (!path.empty() && (path.front() == '/' || path.front() == '\\'))
					path.remove_prefix(1);
				if (const std::optional<std::size_t> r = Rank(path))
					keep.emplace_back(*r, std::move(f));
			}
			std::stable_sort(keep.begin(), keep.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
			files.clear();
			for (auto& k : keep)
				files.push_back(std::move(k.second));
		}

	private:
		static std::string_view Trim(std::string_view s)
		{
			while (!s.empty() && (s.back() == '\r' || s.back() == '\n'))
				s.remove_suffix(1);
			return s;
		}

		static std::string Lower(std::string_view s)
		{
			std::string out(s);
			for (char& c : out)
				c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
			return out;
		}

		std::map<std::string, std::optional<std::size_t>, std::less<>> m_parts;
		std::size_t m_outside = std::numeric_limits<std::size_t>::max(); ///< files outside every part
		bool m_ignore_case = false;
	};

	/// The packs of a game that are on together (Enabled Textures). A file's place counts over all of them.
	class Packs
	{
	public:
		struct Pack
		{
			std::string dir; ///< its folder
			List parts;      ///< the places of its parts in the whole order
		};

		/// `game_dir`: the folder the core reads the game's pack from. Empty with fewer than two packs on, and
		/// when the folder isn't one of the list's packs (another program switched it).
		static Packs Read(const std::string& game_dir)
		{
			namespace fs = std::filesystem;
			Packs out;
			std::error_code ec;
			fs::path game(game_dir);
			if (!game.has_filename())
				game = game.parent_path();
			const fs::path library = game.parent_path() / ".psxr-packs" / game.filename();
			std::ifstream in(library / kPacksFile, std::ios::binary);
			std::string line;
			if (!in || !std::getline(in, line) || List::Trim(line) != kPacksHeader)
				return out;
			std::size_t rank = 0;
			while (std::getline(in, line))
			{
				const std::string_view t = List::Trim(line);
				if (t.size() < 2)
					continue;
				if (t[0] == '=')
				{
					// (operator/ takes a full path as it is)
					out.m_packs.push_back({(library / fs::path(std::string(t.substr(1)))).generic_string(), {}});
					continue;
				}
				const std::size_t space = t.find(' ');
				if ((t[0] != '+' && t[0] != '-') || space == std::string_view::npos)
					continue;
				const std::size_t n = static_cast<std::size_t>(std::strtoul(std::string(t.substr(1, space - 1)).c_str(), nullptr, 10));
				if (n >= out.m_packs.size())
					continue;
				List& l = out.m_packs[n].parts;
				const std::string_view part = t.substr(space + 1);
				if (part.empty())
					l.m_outside = rank;
				else
					l.m_parts.emplace(std::string(part), t[0] == '+' ? std::optional<std::size_t>(rank) : std::nullopt);
				rank++;
			}
			const fs::path in_use = fs::weakly_canonical(game, ec);
			const bool known = !ec && fs::is_directory(game, ec) &&
				std::any_of(out.m_packs.begin(), out.m_packs.end(), [&](const Pack& p) {
					std::error_code pec;
					return fs::weakly_canonical(fs::path(p.dir), pec) == in_use && !pec;
				});
			if (!known || out.m_packs.size() < 2)
				out.m_packs.clear();
			return out;
		}

		bool Empty() const { return m_packs.empty(); }
		std::vector<Pack>& All() { return m_packs; }
		const std::vector<Pack>& All() const { return m_packs; }

		/// Every pack's files in the order to read them, without those of parts that are off. `find`: a pack's
		/// files by its folder, path_of: a file's full path (under the folder).
		template <typename T, typename Find, typename PathOf>
		std::vector<T> Files(Find find, PathOf path_of) const
		{
			std::vector<std::pair<std::size_t, T>> keep;
			for (const Pack& pack : m_packs)
			{
				std::vector<T> files = find(pack.dir);
				std::sort(files.begin(), files.end(),
					[&](const T& a, const T& b) { return InWindowsOrder(path_of(a), path_of(b)); });
				for (T& f : files)
				{
					std::string_view path = path_of(f);
					path.remove_prefix(std::min(path.size(), pack.dir.size()));
					while (!path.empty() && (path.front() == '/' || path.front() == '\\'))
						path.remove_prefix(1);
					if (const std::optional<std::size_t> r = pack.parts.Rank(path))
						keep.emplace_back(*r, std::move(f));
				}
			}
			std::stable_sort(keep.begin(), keep.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
			std::vector<T> out;
			out.reserve(keep.size());
			for (auto& k : keep)
				out.push_back(std::move(k.second));
			return out;
		}

	private:
		std::vector<Pack> m_packs;
	};
} // namespace PsxrTextureParts
