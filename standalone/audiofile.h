// audiofile.h -- opening a sound file as one document this app can draw.
//
// WAV is decoded here, exactly (PCM 8/16/24/32, float 32/64, WAVE_FORMAT_EXTENSIBLE).
// Everything else -- MP3, FLAC, M4A/AAC, OGG/Vorbis, WMA -- goes through Media
// Foundation, which also covers a WAV that the direct reader rejects.
#pragma once

#include "App.h"

#include <string>

namespace melscope {

// Decodes `path` into deinterleaved float channels at the file's own sample rate.
// On failure `error` holds a sentence for the user.
bool loadAudioFile(const std::wstring& path, OfflineSource& out, std::wstring& error);

// The channel count this app is willing to carry. Surround is mixed down.
constexpr int kMaxAudioChannels = 8;

} // namespace melscope
