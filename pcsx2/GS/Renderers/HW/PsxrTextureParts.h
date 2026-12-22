// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later

// PSXR: a texture pack's parts and their order, as the VR menu's Customize page left them
// (src/vr/mods/pack_parts.cpp writes the list). The same file is in the PS1 core
// (src/core/psxr_texture_parts.h). Standard library only.
//
// <pack>/.psxr-parts: a first line kHeader, then one line a part, the top one first: "+" (on) or "-"
// (off) and the part's folder from the pack's own. The first file read for a texture is the one used, so
// the files go in the parts' order, those of a part that is off not at all, and files outside every part
// last. A pack without the list loads as it always has.

#pragma once

#include <algorithm>
#include <cstddef>
#include <fstream>
#include <limits>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace PsxrTextureParts
{
	constexpr const char* kFile = ".psxr-parts";
	constexpr const char* kHeader = "psxr-parts 1";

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

	class List
	{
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

		/// A file's place by its path from the pack's folder: its part's, last outside every part; nullopt: its
		/// part is off.
		std::optional<std::size_t> Rank(std::string_view path) const
		{
			std::string p(path);
			std::replace(p.begin(), p.end(), '\\', '/');
			for (std::size_t at = p.rfind('/'); at != std::string::npos && at > 0; at = p.rfind('/', at - 1))
			{
				const auto it = m_parts.find(std::string_view(p).substr(0, at));
				if (it != m_parts.end())
					return it->second;
			}
			return std::numeric_limits<std::size_t>::max();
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

		std::map<std::string, std::optional<std::size_t>, std::less<>> m_parts;
	};
} // namespace PsxrTextureParts
