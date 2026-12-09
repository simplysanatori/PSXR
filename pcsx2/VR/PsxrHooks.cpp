// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "VR/PsxrHooks.h"

namespace PsxrHooks
{
	void (*AdjustConfig)(Pcsx2Config& config) = nullptr;
	void (*VSync)() = nullptr;
	void (*StateLoaded)() = nullptr;
} // namespace PsxrHooks
