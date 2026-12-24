// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later

// PSXR online: the HTTP function src/OnlineLibrary asks its host for (its README's contract), on
// PSXR's own requests (vr/mods/http.h). https only, no redirects, nothing logged of an address,
// a header or a body.

#pragma once

#include <string>
#include <string_view>

#include "OnlineLibrary/Common.h"

namespace PSXR::VR::Online {

/// Blocks: never on the XR, render or Qt thread.
OnlineLibrary::HttpResponse OnlineRequest(const OnlineLibrary::HttpRequest& request);

/// A host on a Tailscale network: *.ts.net or 100.64.0.0/10. The Steam Frame reaches those only
/// through Tailscale's proxy on the machine itself (no network device there), as Boto VR found.
bool IsTailnetAddress(std::string_view address);

/// A server at home: a private or Tailscale IPv4 address, localhost, a name without a dot or a .local one.
bool IsHomeAddress(std::string_view address);

/// Tests: "host=port,host=port": https to these hosts goes to a plain HTTP server at that port of
/// 127.0.0.1, and every other host gets no connection. "" as always.
void SetTestHosts(const std::string& hosts);
/// The port of an address's host; 0: no test hosts are set, -1: they are, and it is none of them.
int TestPort(std::string_view url);
/// Tests: another proxy in place of Tailscale's own ("" back to it), and its answer forgotten.
void SetTestProxy(const std::string& proxy);

} // namespace PSXR::VR::Online
