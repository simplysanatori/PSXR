// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0+
//
// PSXR: a CHD with one 2448-byte block per hunk (Dreamcast CHDs are made so) killed the game list
// scan: Detect's tries at a data offset of 150 * 2048 bytes (Nero images) split every sector over
// two hunks, and ThreadedFileReader::CopyBlocks copied a whole sector for each piece, past the end
// of tryIsoType's buffer on the stack ("stack smashing detected"). The test makes such a CHD
// (version 5, uncompressed, no TOC) and reads it the way Detect does.

#include "CDVD/ChdFileReader.h"
#include "CDVD/IsoFileFormats.h"

#include "common/FileSystem.h"
#include "common/Path.h"

#include <gtest/gtest.h>

#include <array>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

namespace
{
	constexpr u32 kUnit = 2448; // a CD frame with its subchannel, as chdman makes them
	constexpr u32 kHunks = 200; // past sector 17 at the Nero offset
	constexpr u32 kNeroOffset = 150 * 2048;

	u8 Pattern(u64 pos)
	{
		return static_cast<u8>((pos * 131u + (pos >> 8) * 7u + 1u) & 0xff);
	}

	void Put32(std::vector<u8>& b, size_t at, u32 v)
	{
		for (int i = 0; i < 4; i++)
			b[at + i] = static_cast<u8>(v >> (24 - 8 * i));
	}

	void Put64(std::vector<u8>& b, size_t at, u64 v)
	{
		for (int i = 0; i < 8; i++)
			b[at + i] = static_cast<u8>(v >> (56 - 8 * i));
	}

	/// A CHD v5, uncompressed, one unit per hunk. Hunk h is stored at file block h + 1 (the header
	/// and the map fill block 0); `zero`: every hunk unmapped (reads as zeros).
	std::string MakeChd(const char* name, bool zero)
	{
		const std::string path = Path::Combine(::testing::TempDir(), name);
		std::vector<u8> file(static_cast<size_t>(kHunks + 1) * kUnit, 0);
		std::memcpy(file.data(), "MComprHD", 8);
		Put32(file, 8, 124);                            // header length
		Put32(file, 12, 5);                             // version
		Put64(file, 32, u64{kHunks} * kUnit);          // logical bytes
		Put64(file, 40, 124);                           // map offset
		Put64(file, 48, 0);                             // no metadata (no TOC)
		Put32(file, 56, kUnit);                         // hunk bytes
		Put32(file, 60, kUnit);                         // unit bytes
		for (u32 h = 0; h < kHunks; h++)
		{
			Put32(file, 124 + 4 * h, zero ? 0 : h + 1);
			if (!zero)
				for (u32 i = 0; i < kUnit; i++)
					file[(h + 1) * kUnit + i] = Pattern(u64{h} * kUnit + i);
		}
		std::FILE* f = std::fopen(path.c_str(), "wb");
		EXPECT_NE(f, nullptr);
		if (f)
		{
			EXPECT_EQ(std::fwrite(file.data(), 1, file.size(), f), file.size());
			std::fclose(f);
		}
		return path;
	}
} // namespace

// What tryIsoType's read does at the Nero offset: one sector into a 2048-byte place. Nothing past
// it is written, and the bytes are the image's from the sector's start on.
TEST(CdvdChd, SectorSplitOverTwoHunksStaysInItsBuffer)
{
	const std::string path = MakeChd("psxr-split.chd", false);
	ChdFileReader reader;
	ASSERT_TRUE(reader.Open(path, nullptr));
	for (const u32 size : {2048u, 2336u, 2352u, 2448u})
	{
		reader.SetDataOffset(kNeroOffset);
		reader.SetBlockSize(size);
		for (const u32 lsn : {16u, 17u, 40u})
		{
			std::vector<u8> buf(size + 4096, 0xcd);
			const int got = reader.ReadSync(buf.data(), lsn, 1);
			EXPECT_EQ(got, static_cast<int>(size)) << size << " lsn " << lsn;
			const u64 start = u64{lsn} * kUnit + kNeroOffset;
			for (u32 i = 0; i < size; i++)
				ASSERT_EQ(buf[i], Pattern(start + i)) << size << " lsn " << lsn << " byte " << i;
			for (size_t i = size; i < buf.size(); i++)
				ASSERT_EQ(buf[i], 0xcd) << size << " lsn " << lsn << ": written past the sector at " << i;
		}
	}
	reader.Close();
	FileSystem::DeleteFilePath(path.c_str());
}

// Two sectors in one read keep their places (m_blocksize apart).
TEST(CdvdChd, TwoSectorsAtTheNeroOffset)
{
	const std::string path = MakeChd("psxr-two.chd", false);
	ChdFileReader reader;
	ASSERT_TRUE(reader.Open(path, nullptr));
	reader.SetDataOffset(kNeroOffset);
	reader.SetBlockSize(2048);
	std::vector<u8> buf(2 * 2048 + 4096, 0xcd);
	EXPECT_EQ(reader.ReadSync(buf.data(), 20, 2), 2 * 2048);
	for (u32 s = 0; s < 2; s++)
		for (u32 i = 0; i < 2048; i++)
			ASSERT_EQ(buf[s * 2048 + i], Pattern(u64{20 + s} * kUnit + kNeroOffset + i)) << s << " " << i;
	for (size_t i = 2 * 2048; i < buf.size(); i++)
		ASSERT_EQ(buf[i], 0xcd) << i;
	reader.Close();
	FileSystem::DeleteFilePath(path.c_str());
}

// The game list's path: a CHD that is no PlayStation disc (all zeros) opens without a crash and
// goes through every one of Detect's tries.
TEST(CdvdChd, DetectOnANonPlayStationChd)
{
	const std::string path = MakeChd("psxr-zero.chd", true);
	InputIsoFile iso;
	EXPECT_TRUE(iso.Open(path, nullptr));
	EXPECT_EQ(iso.GetType(), ISOTYPE_AUDIO); // the last guess, as for any unknown disc
	iso.Close();
	FileSystem::DeleteFilePath(path.c_str());
}
