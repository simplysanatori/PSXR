// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0

// Host backends the libretro core leaves out: no Cubeb/SDL audio or SDL input (the frontend owns both),
// no HTTP (achievements stay off), no D-Bus screensaver calls.

#include "util/audio_stream.h"
#include "util/http_downloader.h"
#include "util/input_source.h"
#include "util/platform_misc.h"

#include "common/error.h"

#ifdef _WIN32
#include "common/windows_headers.h"
#else
#include <unistd.h>
#endif

std::vector<std::pair<std::string, std::string>> AudioStream::GetCubebDriverNames()
{
  return {};
}

std::vector<AudioStream::DeviceInfo> AudioStream::GetCubebOutputDevices(const char* driver, u32 sample_rate)
{
  return {};
}

std::unique_ptr<AudioStream> AudioStream::CreateCubebAudioStream(u32 sample_rate,
                                                                 const AudioStreamParameters& parameters,
                                                                 const char* driver_name, const char* device_name,
                                                                 Error* error)
{
  Error::SetStringView(error, "Cubeb is not available in the libretro core.");
  return {};
}

std::unique_ptr<AudioStream> AudioStream::CreateSDLAudioStream(u32 sample_rate, const AudioStreamParameters& parameters,
                                                               Error* error)
{
  Error::SetStringView(error, "SDL audio is not available in the libretro core.");
  return {};
}

std::unique_ptr<InputSource> InputSource::CreateSDLSource()
{
  return {};
}

#ifdef _WIN32
std::unique_ptr<InputSource> InputSource::CreateDInputSource()
{
  return {};
}

std::unique_ptr<InputSource> InputSource::CreateXInputSource()
{
  return {};
}

std::unique_ptr<InputSource> InputSource::CreateWin32RawInputSource()
{
  return {};
}
#endif

std::unique_ptr<HTTPDownloader> HTTPDownloader::Create(std::string user_agent)
{
  return {};
}

bool PlatformMisc::InitializeSocketSupport(Error* error)
{
  return true;
}

void PlatformMisc::SuspendScreensaver()
{
}

void PlatformMisc::ResumeScreensaver()
{
}

size_t PlatformMisc::GetRuntimePageSize()
{
#ifdef _WIN32
  SYSTEM_INFO si = {};
  GetSystemInfo(&si);
  return si.dwPageSize;
#else
  const long res = sysconf(_SC_PAGESIZE);
  return (res > 0) ? static_cast<size_t>(res) : 0;
#endif
}

bool PlatformMisc::PlaySoundAsync(const char* path)
{
  return false;
}
