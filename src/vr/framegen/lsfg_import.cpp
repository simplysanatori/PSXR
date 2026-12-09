// Copyright 2026 AzaharVR contributors
// Licensed under GPLv3 or any later version
// Refer to the license.txt file included.

// PSXR frame gen: Azahar VR's lsfg_import.cpp (3bb6fc016), PSXR's log. AzaharVR: Import
// Lossless.dll (the VR menu's Graphics section, under Frame Generation): the
// player's own Lossless.dll copied where Frame Generation looks first.

#include <filesystem>
#include <system_error>

#include "vr/log.h"
#include "vr/framegen/frame_gen_logic.h"
#include "vr/framegen/lsfg/lsfg.h"

namespace PSXR::VR::FrameGen {

LosslessImport ImportLosslessDll(const std::string& from, const std::string& user_dir) {
    namespace fs = std::filesystem;
    const int valid = lsfg_dll_validate(from.c_str());
    if (valid == LSFG_NOT_INSTALLED || valid == LSFG_UNREADABLE) {
        VR_LOG_WARNING("lsfg: import: %s", lsfg_status_name(valid));
        return LosslessImport::NotRead;
    }
    if (valid != LSFG_OK) {
        VR_LOG_WARNING("lsfg: import: %s", lsfg_status_name(valid));
        return LosslessImport::NotLossless;
    }
    const std::string to = ImportedLosslessDllPath(user_dir);
    if (to.empty()) {
        return LosslessImport::NotCopied;
    }
    std::error_code ec;
    const fs::path dest(to);
    fs::create_directories(dest.parent_path(), ec);
    if (fs::exists(dest, ec) && fs::equivalent(fs::path(from), dest, ec)) {
        RequestFrameGenRecheck(); // already the one in use
        return LosslessImport::Imported;
    }
    fs::path temp = dest;
    temp += ".part";
    fs::remove(temp, ec);
    ec.clear();
    fs::copy_file(fs::path(from), temp, fs::copy_options::overwrite_existing, ec);
    if (!ec) {
        fs::rename(temp, dest, ec);
    }
    if (ec) {
        std::error_code ignored;
        fs::remove(temp, ignored);
        VR_LOG_WARNING("lsfg: import: copy failed: %s", ec.message().c_str());
        return LosslessImport::NotCopied;
    }
    VR_LOG_INFO("lsfg: Lossless.dll imported into the user folder's lsfg folder");
    RequestFrameGenRecheck();
    return LosslessImport::Imported;
}

const char* LosslessImportToast(LosslessImport result) {
    switch (result) { // drafts
    case LosslessImport::Imported:
        return "Lossless.dll Imported";
    case LosslessImport::NotRead:
        return "Lossless.dll Not Read";
    case LosslessImport::NotLossless:
        return "Not Lossless Scaling's Lossless.dll";
    case LosslessImport::NotCopied:
        return "Lossless.dll Not Copied";
    }
    return "";
}

} // namespace PSXR::VR::FrameGen
