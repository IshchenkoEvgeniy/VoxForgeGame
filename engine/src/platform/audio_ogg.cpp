#include "platform/audio.h"

#include <SDL3/SDL.h>
#include <algorithm>
#include <climits>
#include <format>

#define STB_VORBIS_NO_STDIO
#define STB_VORBIS_NO_PUSHDATA_API
#define STB_VORBIS_HEADER_ONLY
#include <stb_vorbis.c>

namespace vf::platform {
namespace {

f32 whole(f32 x) { // Vorbis may go a little beyond, a broken file anywhere
    return x >= -1 && x <= 1 ? x : (x > 1 ? 1.0f : (x < -1 ? -1.0f : 0.0f));
}

} // namespace

struct OggFile {
    stb_vorbis* vorbis = nullptr;
    OggInfo info;
};

OggFile* ogg_open(std::string_view file, OggInfo* info, std::string* error) {
    int why = 0;
    stb_vorbis* v = file.empty() || file.size() > INT_MAX
                        ? nullptr
                        : stb_vorbis_open_memory(reinterpret_cast<const unsigned char*>(file.data()),
                                                 static_cast<int>(file.size()), &why, nullptr);
    if (!v) {
        *error = std::format("not an OGG Vorbis file (stb_vorbis error {})", why);
        return nullptr;
    }
    const stb_vorbis_info i = stb_vorbis_get_info(v);
    auto* o = new OggFile{v, {}};
    o->info.rate = i.sample_rate;
    o->info.channels = i.channels == 1 ? 1u : 2u;
    o->info.frames = stb_vorbis_stream_length_in_samples(v);
    if (o->info.rate < 1000 || o->info.rate > 192000 || o->info.frames == 0) {
        *error = "an OGG file without sound";
        ogg_close(o);
        return nullptr;
    }
    *info = o->info;
    return o;
}

void ogg_close(OggFile* o) {
    if (o) {
        stb_vorbis_close(o->vorbis);
        delete o;
    }
}

u32 ogg_read(OggFile* o, f32* to, u32 frames) {
    const int channels = static_cast<int>(o->info.channels);
    u32 done = 0;
    while (done < frames) {
        const int want = static_cast<int>(std::min(frames - done, 1u << 16)) * channels;
        const int got = stb_vorbis_get_samples_float_interleaved(o->vorbis, channels,
                                                                 to + usize{done} * o->info.channels, want);
        if (got <= 0) {
            break;
        }
        done += static_cast<u32>(got);
    }
    for (usize i = 0; i < usize{done} * o->info.channels; ++i) {
        to[i] = whole(to[i]);
    }
    return done;
}

void ogg_rewind(OggFile* o) {
    stb_vorbis_seek_start(o->vorbis);
}

bool audio_decode_ogg(std::string_view file, u32 rate, std::vector<f32>* samples, u32* channels,
                      std::string* error) {
    OggInfo info;
    OggFile* o = ogg_open(file, &info, error);
    if (!o) {
        return false;
    }
    std::vector<f32> raw(usize{info.frames} * info.channels);
    raw.resize(usize{ogg_read(o, raw.data(), info.frames)} * info.channels);
    ogg_close(o);
    *channels = info.channels;
    if (info.rate == rate) {
        *samples = std::move(raw);
        return true;
    }
    const SDL_AudioSpec from{SDL_AUDIO_F32, static_cast<int>(info.channels), static_cast<int>(info.rate)};
    const SDL_AudioSpec to{SDL_AUDIO_F32, static_cast<int>(info.channels), static_cast<int>(rate)};
    Uint8* converted = nullptr;
    int size = 0;
    if (!SDL_ConvertAudioSamples(&from, reinterpret_cast<const Uint8*>(raw.data()),
                                 static_cast<int>(raw.size() * sizeof(f32)), &to, &converted, &size)) {
        *error = SDL_GetError();
        return false;
    }
    const auto* f = reinterpret_cast<const f32*>(converted);
    samples->assign(f, f + static_cast<usize>(size) / sizeof(f32) / info.channels * info.channels);
    std::ranges::transform(*samples, samples->begin(), whole);
    SDL_free(converted);
    return true;
}

} // namespace vf::platform
