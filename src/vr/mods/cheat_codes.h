// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later

// PSXR next-files: the cheats the player adds in the Cheats segment (Add Cheat, Install Cheat
// File), in each console's own code form: Azahar VR's cheat_entry.h and its alt cores'
// CheatDb::NormalizeTyped for PS1 GameShark, PSP CWCheat and PS2 pnach. Plain C++ (no core, menu
// or network): the menu checks a typed code with it as it is typed, the mods service reads files
// with it, and the tests reach all of it.
//
// What a code is kept as (mods_service.h Code):
//   PS1  "XXXXXXXX YYYY" a line (GameShark: an 8-digit address, a 4-digit value)
//   PSP  "_L 0xXXXXXXXX 0xYYYYYYYY" a line (CWCheat)
//   PS2  "patch=1,EE,XXXXXXXX,extended,YYYYYYYY" a line (PCSX2's pnach; a raw code is "extended")
// Typed text may be in lower case, with more spaces, commas or '+' between words, several codes
// on one line, a pair as one word (PS1 12 digits, PS2 and PSP 16), PSP lines without "_L" or "0x",
// and PS2 lines as raw pairs or as pnach "patch=" lines.

#pragma once

#include <string>
#include <vector>

namespace PSXR::VR::Mods::Codes {

/// Add Cheat's code field hint for the console ("PS1", "PS2", "PSP").
const char* CodeHint(const std::string& console);

/// A typed code: "" and `code` set (one code a line, as above) if it is one for the console, else
/// why not, in Azahar's words ("Enter a Code", "Line 2: Not a Code"), and `code` left alone.
std::string NormalizeTyped(const std::string& text, const std::string& console, std::string& code);

struct FileCheat {
    std::string name;
    std::string code; ///< as NormalizeTyped gives it
};

struct FileCheats {
    std::vector<FileCheat> cheats; ///< the valid ones, in file order
    int skipped = 0;               ///< cheats with a line that is not a code
};

/// A cheat file in the console's form, but libretro's .cht (the mods service reads those with
/// CheatDb::ParseCht): "[Name]" starts a cheat (Azahar's and PCSX2's pnach groups), and PSP's
/// "_C0 Name" / "_C1 Name" (CWCheat's); code lines before any name make one cheat called
/// `fallback_name` (a plain list of codes, a pnach file with no groups). Notes and other keys are
/// left out: "*", "//", "#" and ";" lines, CWCheat's "_S" and "_G", pnach's "gametitle=",
/// "comment=", "author=", "description=". A cheat with a line that is not a code is skipped
/// (counted).
FileCheats ParseCheatFile(const std::string& text, const std::string& console,
                          const std::string& fallback_name);

/// libretro's .cht (cheat0_desc = ...): the mods service reads it with CheatDb::ParseCht.
bool IsChtText(const std::string& text);

} // namespace PSXR::VR::Mods::Codes
