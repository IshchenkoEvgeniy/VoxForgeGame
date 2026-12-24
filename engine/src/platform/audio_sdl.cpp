#include "platform/audio.h"

#include <SDL3/SDL.h>
#include <algorithm>

namespace vf::platform {

struct AudioOut {
    SDL_AudioStream* stream = nullptr;
    AudioFill fill = nullptr;
    void* user = nullptr;
};

namespace {

constexpr int kOutRate = 48000;

void SDLCALL feed(void* user, SDL_AudioStream* stream, int more, int) {
    auto* out = static_cast<AudioOut*>(user);
    constexpr int kFrames = 512;
    f32 buffer[kFrames * 2];
    for (int left = more / static_cast<int>(2 * sizeof(f32)) + 1; left > 0;) {
        const int n = std::min(left, kFrames);
        out->fill(buffer, static_cast<u32>(n), out->user);
        if (!SDL_PutAudioStreamData(stream, buffer, n * static_cast<int>(2 * sizeof(f32)))) {
            return;
        }
        left -= n;
    }
}

} // namespace

AudioOut* audio_open(AudioFill fill, void* user, std::string* error) {
    if (!SDL_InitSubSystem(SDL_INIT_AUDIO)) {
        *error = SDL_GetError();
        return nullptr;
    }
    auto* out = new AudioOut{nullptr, fill, user};
    const SDL_AudioSpec spec{SDL_AUDIO_F32, 2, kOutRate};
    out->stream = SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec, feed, out);
    if (!out->stream || !SDL_ResumeAudioStreamDevice(out->stream)) {
        *error = SDL_GetError();
        audio_close(out);
        return nullptr;
    }
    return out;
}

void audio_close(AudioOut* out) {
    if (!out) {
        return;
    }
    SDL_DestroyAudioStream(out->stream); // waits for `feed`
    delete out;
    SDL_QuitSubSystem(SDL_INIT_AUDIO);
}

void audio_lock(AudioOut* out) {
    SDL_LockAudioStream(out->stream);
}

void audio_unlock(AudioOut* out) {
    SDL_UnlockAudioStream(out->stream);
}

std::string audio_device(AudioOut* out) {
    const char* name = SDL_GetAudioDeviceName(SDL_GetAudioStreamDevice(out->stream));
    return name ? name : "";
}

bool audio_decode_wav(std::string_view file, u32 rate, std::vector<f32>* samples, u32* channels,
                      std::string* error) {
    SDL_AudioSpec spec{};
    Uint8 *raw = nullptr, *converted = nullptr;
    Uint32 raw_size = 0;
    int size = 0;
    SDL_IOStream* io = SDL_IOFromConstMem(file.data(), file.size());
    bool ok = io && SDL_LoadWAV_IO(io, true, &spec, &raw, &raw_size);
    if (ok) {
        const SDL_AudioSpec want{SDL_AUDIO_F32, std::min(spec.channels, 2), static_cast<int>(rate)};
        ok = SDL_ConvertAudioSamples(&spec, raw, static_cast<int>(raw_size), &want, &converted, &size);
        if (ok) {
            const auto* f = reinterpret_cast<const f32*>(converted);
            *channels = static_cast<u32>(want.channels);
            const usize n = static_cast<usize>(size) / sizeof(f32) / *channels * *channels;
            samples->assign(f, f + n);
            for (f32& x : *samples) { // files of floats may hold anything
                x = x >= -1 && x <= 1 ? x : (x > 1 ? 1.0f : (x < -1 ? -1.0f : 0.0f));
            }
        }
    }
    if (!ok) {
        *error = SDL_GetError();
    }
    SDL_free(raw);
    SDL_free(converted);
    return ok;
}

} // namespace vf::platform
