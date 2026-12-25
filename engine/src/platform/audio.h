#pragma once

#include "core/types.h"

#include <string>
#include <string_view>
#include <vector>

// The sound card (SDL3). It asks for sound on its own thread.
namespace vf::platform {

struct AudioOut;
// Fills `frames` stereo frames (48 kHz, -1..1) on the thread of the card, while the output is locked.
using AudioFill = void (*)(f32* stereo, u32 frames, void* user);

AudioOut* audio_open(AudioFill fill, void* user,
                     std::string* error); // the default device; follows its changes
void audio_close(AudioOut* out);
void audio_lock(AudioOut* out); // `fill` waits: hold it for microseconds
void audio_unlock(AudioOut* out);
std::string audio_device(AudioOut* out);

// A .wav file as f32 at `rate`, one or two channels. Needs no device.
bool audio_decode_wav(std::string_view file, u32 rate, std::vector<f32>* samples, u32* channels,
                      std::string* error);
// The same for a whole .ogg file (Vorbis).
bool audio_decode_ogg(std::string_view file, u32 rate, std::vector<f32>* samples, u32* channels,
                      std::string* error);

// An .ogg file piece by piece. `file` must stay in memory as long as it is open. One thread at a time.
struct OggFile;
struct OggInfo {
    u32 rate = 0, channels = 0; // one or two channels
    u32 frames = 0;
};
OggFile* ogg_open(std::string_view file, OggInfo* info, std::string* error); // null: `error` says why
void ogg_close(OggFile* ogg);
u32 ogg_read(OggFile* ogg, f32* interleaved, u32 frames); // fewer than `frames`: the end
void ogg_rewind(OggFile* ogg);

} // namespace vf::platform
