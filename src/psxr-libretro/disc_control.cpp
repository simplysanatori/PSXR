// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0

#include "disc_control.h"

#include "core/cdrom.h"
#include "core/system.h"

#include "util/cd_image.h"

#include "common/error.h"
#include "common/log.h"
#include "common/path.h"

#include <algorithm>
#include <cstring>

Log_SetChannel(PSXRDisc);

namespace PSXRDisc {
namespace {
struct State
{
  std::string path;                  // the game's file (.m3u, .cue, .chd...)
  std::unique_ptr<CDImage> checked;  // opened in retro_load_game, until the system boots
  std::unique_ptr<CDImage> tray;     // the disc taken out while the tray is open
  bool open = false;                 // the tray is open
  unsigned chosen = 0;               // the disc to put in when it shuts
  unsigned initial_index = 0;        // set_initial_image
  std::string initial_path;
  // What the game did with the drive (CDROM's counts) since the tray last opened or shut, and frames since it shut.
  u32 mark_replies = 0, mark_commands = 0;
  int frames_since_shut = -1;
};
State s_state;

/// The disc the frontend asks about: out of the drive while the tray is open, else the one in it (before the boot,
/// the one retro_load_game opened).
const CDImage* Current()
{
  if (s_state.open)
    return s_state.tray.get();
  if (System::IsValid() && CDROM::HasMedia())
    return CDROM::GetMedia();
  return s_state.checked.get();
}

unsigned Count(const CDImage* image)
{
  if (!image)
    return 0;
  return image->HasSubImages() ? image->GetSubImageCount() : 1u;
}

bool RETRO_CALLCONV GetEjectState()
{
  return s_state.open;
}

bool RETRO_CALLCONV SetEjectState(bool ejected)
{
  if (!System::IsValid())
    return false;
  if (ejected == s_state.open)
    return true;

  if (ejected)
  {
    // The lid opens: the disc comes out (DuckStation's swap timing, the game is told the shell is open).
    std::unique_ptr<CDImage> disc = CDROM::RemoveMedia(true);
    s_state.chosen = disc ? (disc->HasSubImages() ? disc->GetCurrentSubImage() : 0u) : 0u;
    s_state.tray = std::move(disc);
    s_state.open = true;
    s_state.mark_replies = CDROM::PSXRShellOpenReplies();
    s_state.mark_commands = CDROM::PSXRCommands();
    s_state.frames_since_shut = -1;
    INFO_LOG("Tray open (disc {} out)", s_state.chosen + 1);
    return true;
  }

  // The lid shuts with the chosen disc. A state saved with the tray open leaves nothing in hand: open the game again.
  Error error;
  if (!s_state.tray && !(s_state.tray = CDImage::Open(s_state.path.c_str(), false, &error)))
  {
    ERROR_LOG("Can't open '{}' to close the tray: {}", s_state.path, error.GetDescription());
    return false;
  }
  const unsigned count = Count(s_state.tray.get());
  if (s_state.chosen >= count)
  {
    // libretro's "no disc" index: the tray stays open.
    WARNING_LOG("No disc chosen (index {} of {}): the tray stays open", s_state.chosen, count);
    return false;
  }
  if (s_state.tray->HasSubImages() && s_state.tray->GetCurrentSubImage() != s_state.chosen &&
      !s_state.tray->SwitchSubImage(s_state.chosen, &error))
  {
    ERROR_LOG("Can't change to disc {}: {}", s_state.chosen + 1, error.GetDescription());
    return false;
  }
  const DiscRegion region = System::GetRegionForImage(s_state.tray.get());
  CDROM::InsertMedia(std::move(s_state.tray), region);
  s_state.open = false;
  System::ClearMemorySaveStates();
  INFO_LOG("Tray shut with disc {} of {}; while it was open the game sent {} commands and was told {} times the lid "
           "was open",
           s_state.chosen + 1, count, CDROM::PSXRCommands() - s_state.mark_commands,
           CDROM::PSXRShellOpenReplies() - s_state.mark_replies);
  s_state.mark_replies = CDROM::PSXRShellOpenReplies();
  s_state.mark_commands = CDROM::PSXRCommands();
  s_state.frames_since_shut = 0;
  return true;
}

unsigned RETRO_CALLCONV GetImageIndex()
{
  if (s_state.open)
    return s_state.chosen;
  const CDImage* image = Current();
  return (image && image->HasSubImages()) ? image->GetCurrentSubImage() : 0u;
}

bool RETRO_CALLCONV SetImageIndex(unsigned index)
{
  if (s_state.open)
  {
    // Any index while the tray is open; one past the last is libretro's "no disc".
    s_state.chosen = index;
    return true;
  }
  // The frontend should open the tray first; a change with it shut is DuckStation's own swap (the lid opens and
  // shuts by itself).
  const CDImage* image = Current();
  if (!System::IsValid() || !image || index >= Count(image))
    return false;
  if (index == GetImageIndex())
    return true;
  return System::SwitchMediaSubImage(index);
}

unsigned RETRO_CALLCONV GetNumImages()
{
  return Count(Current());
}

bool RETRO_CALLCONV ReplaceImageIndex(unsigned, const retro_game_info*)
{
  return false; // the discs are the .m3u's
}

bool RETRO_CALLCONV AddImageIndex()
{
  return false;
}

bool RETRO_CALLCONV SetInitialImage(unsigned index, const char* path)
{
  // Before retro_load_game: the disc to boot from, kept only if it's for the game loaded.
  s_state.initial_index = index;
  s_state.initial_path = path ? path : "";
  return true;
}

bool RETRO_CALLCONV GetImageLabel(unsigned index, char* label, size_t len)
{
  const CDImage* image = Current();
  if (!label || len == 0 || !image || index >= Count(image))
    return false;
  std::string name = image->HasSubImages() ? image->GetSubImageMetadata(index, "title") : std::string();
  if (name.empty())
    name = image->HasSubImages() ? image->GetSubImageMetadata(index, "file_title") :
                                   std::string(Path::GetFileTitle(s_state.path));
  std::strncpy(label, name.c_str(), len - 1);
  label[len - 1] = '\0';
  return true;
}

const retro_disk_control_ext_callback s_ext = {
  SetEjectState, GetEjectState, GetImageIndex,   SetImageIndex, GetNumImages, ReplaceImageIndex,
  AddImageIndex, SetInitialImage, nullptr,       GetImageLabel,
};
const retro_disk_control_callback s_plain = {SetEjectState, GetEjectState,     GetImageIndex, SetImageIndex,
                                             GetNumImages,  ReplaceImageIndex, AddImageIndex};
} // namespace

void OnLoadGame(retro_environment_t environment, const std::string& path, std::unique_ptr<CDImage> disc)
{
  s_state.path = path;
  s_state.checked = std::move(disc);
  s_state.tray.reset();
  s_state.open = false;
  s_state.chosen = 0;
  if (s_state.initial_path != path)
    s_state.initial_index = 0;

  unsigned version = 0;
  if (environment(RETRO_ENVIRONMENT_GET_DISK_CONTROL_INTERFACE_VERSION, &version) && version >= 1)
    environment(RETRO_ENVIRONMENT_SET_DISK_CONTROL_EXT_INTERFACE, const_cast<retro_disk_control_ext_callback*>(&s_ext));
  else
    environment(RETRO_ENVIRONMENT_SET_DISK_CONTROL_INTERFACE, const_cast<retro_disk_control_callback*>(&s_plain));
  INFO_LOG("Disc control ({}): {} disc(s)", version >= 1 ? "ext" : "plain", Count(s_state.checked.get()));
}

unsigned BootIndex()
{
  return (s_state.initial_index < Count(s_state.checked.get())) ? s_state.initial_index : 0u;
}

void OnBooted()
{
  s_state.checked.reset();
}

void AfterFrame()
{
  // Five seconds after the tray shut: what the game has done with the drive since (lid-open replies stop once it
  // has seen the lid shut).
  if (s_state.frames_since_shut < 0 || ++s_state.frames_since_shut < 300)
    return;
  s_state.frames_since_shut = -1;
  INFO_LOG("Since the tray shut the game sent {} commands; {} replies still said the lid was open",
           CDROM::PSXRCommands() - s_state.mark_commands, CDROM::PSXRShellOpenReplies() - s_state.mark_replies);
}

namespace {
constexpr u32 STATE_MAGIC = 0x44525850u; // "PXRD"
constexpr u32 STATE_VERSION = 1;
struct StateHeader
{
  u32 magic, version, index, open;
};
bool s_header_loaded = false; // the last state had the header (its disc is set)
} // namespace

size_t StateHeaderSize()
{
  return sizeof(StateHeader);
}

void WriteStateHeader(u8* dst)
{
  const StateHeader h = {STATE_MAGIC, STATE_VERSION, GetImageIndex(), s_state.open ? 1u : 0u};
  std::memcpy(dst, &h, sizeof(h));
}

size_t ReadStateHeader(const u8* src, size_t size)
{
  s_header_loaded = false;
  StateHeader h;
  if (size < sizeof(h))
    return 0;
  std::memcpy(&h, src, sizeof(h));
  if (h.magic != STATE_MAGIC || h.version != STATE_VERSION)
    return 0;
  if (!System::IsValid())
    return sizeof(h);

  // The game's disc, out of the drive (or the tray), then the state's one of it.
  Error error;
  std::unique_ptr<CDImage> disc = CDROM::HasMedia() ? CDROM::RemoveMedia(false) : std::move(s_state.tray);
  if (!disc && !(disc = CDImage::Open(s_state.path.c_str(), false, &error)))
  {
    ERROR_LOG("Can't open '{}' for the state's disc: {}", s_state.path, error.GetDescription());
    return sizeof(h);
  }
  if (disc->HasSubImages() && h.index < disc->GetSubImageCount() && disc->GetCurrentSubImage() != h.index &&
      !disc->SwitchSubImage(h.index, &error))
  {
    ERROR_LOG("Can't change to the state's disc {}: {}", h.index + 1, error.GetDescription());
  }
  s_state.chosen = h.index;
  s_state.open = (h.open != 0);
  if (s_state.open)
  {
    s_state.tray = std::move(disc);
  }
  else
  {
    const DiscRegion region = System::GetRegionForImage(disc.get());
    CDROM::InsertMedia(std::move(disc), region);
  }
  s_header_loaded = true;
  INFO_LOG("State: disc {}, tray {}", h.index + 1, s_state.open ? "open" : "shut");
  return sizeof(h);
}

void OnStateLoaded()
{
  s_state.frames_since_shut = -1;
  if (s_header_loaded)
    return;
  // A state without the header: whatever disc is in stays (the raw state has none); the tray is open if empty.
  s_state.tray.reset();
  s_state.open = System::IsValid() && !CDROM::HasMedia();
  s_state.chosen = s_state.open ? 0u : GetImageIndex();
}

void Reset()
{
  s_state = {};
}

} // namespace PSXRDisc
