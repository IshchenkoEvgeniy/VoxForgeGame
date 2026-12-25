// Sounds: the mixer, files of packs, core:sound and core:emitter (engine/src/audio, app/sounds).
#include "app/engine.h"
#include "core/strings.h"
#include "platform/audio.h"
#include "platform/platform.h"
#include "test.h"

#include <algorithm>
#include <cmath>
#include <memory>
#include <string>
#include <vector>

namespace {

using namespace vf;
using vf::test::Runner;

constexpr const char* kPack = "engine/tests/content/core";

std::shared_ptr<const audio::Clip> steady(u32 frames, f32 value = 0.5f, u32 channels = 1) {
    auto c = std::make_shared<audio::Clip>();
    c->channels = channels;
    c->samples.assign(usize{frames} * channels, value);
    return c;
}

struct Heard {
    f32 left = 0, right = 0; // the loudest
};
Heard listen(audio::Mixer& m, u32 frames) {
    std::vector<f32> out(usize{frames} * 2, 7.0f);
    m.mix(out.data(), frames);
    Heard h;
    for (u32 i = 0; i < frames; ++i) {
        h.left = std::max(h.left, std::abs(out[usize{i} * 2]));
        h.right = std::max(h.right, std::abs(out[usize{i} * 2 + 1]));
    }
    return h;
}

audio::Voice at(f64 x, f64 z, f32 range = 20) {
    audio::Voice v;
    v.clip = steady(4800);
    v.pos[0] = x;
    v.pos[2] = z;
    v.range = range;
    return v;
}

void places(Runner& t) {
    t.begin("audio: distance and side");
    VF_CHECK(t, audio::loudness(0, 20) == 1 && audio::loudness(1, 20) == 1);
    VF_CHECK(t, audio::loudness(20, 20) == 0 && audio::loudness(1e9f, 20) == 0);
    VF_CHECK(t, audio::loudness(NAN, 20) == 0);
    f32 last = 1.1f;
    for (f32 d = 1; d < 20; d += 0.5f) {
        VF_CHECK(t, audio::loudness(d, 20) < last);
        last = audio::loudness(d, 20);
    }
    const auto hear = [&](audio::Voice v, bool present = true) {
        audio::Mixer m;
        m.set_listener({{100, 0, 0}, {1, 0, 0}, present});
        (void)m.play(v);
        return listen(m, 480);
    };
    const Heard ahead = hear(at(100, 5)), right = hear(at(105, 0)), left = hear(at(95, 0));
    VF_CHECK(t, std::abs(ahead.left - ahead.right) < 1e-3f && ahead.left > 0.1f);
    VF_CHECK(t, right.right > right.left * 3 && right.left > 0);
    VF_CHECK(t, std::abs(left.left - right.right) < 1e-3f);
    VF_CHECK(t, hear(at(100, 10)).left < ahead.left);
    VF_CHECK(t, hear(at(100, 25)).left == 0);
    VF_CHECK(t, hear(at(100, 5), false).left == 0);                      // nobody listens
    VF_CHECK(t, std::abs(hear(at(0, 0, 0), false).left - 0.5f) < 1e-3f); // heard everywhere
}

void playing(Runner& t) {
    t.begin("audio: pitch, loops, fading, volumes");
    audio::Mixer m;
    audio::Voice v = at(0, 0, 0);
    const u32 slow = m.play(v);
    v.pitch = 2;
    const u32 fast = m.play(v);
    (void)listen(m, 2500);
    VF_CHECK(t, m.playing(slow) && !m.playing(fast) && m.count() == 1);
    (void)listen(m, 2500);
    VF_CHECK(t, m.count() == 0);
    m.release_finished();
    VF_CHECK(t, v.clip.use_count() == 1); // the mixer lets go of the clip
    VF_CHECK(t, listen(m, 480).left == 0);

    v.pitch = 1;
    v.loop = true;
    const u32 loop = m.play(v);
    VF_CHECK(t, listen(m, 480).left < 0.1f); // comes softly
    for (int i = 0; i < 40; ++i) {
        (void)listen(m, 4800);
    }
    VF_CHECK(t, m.playing(loop) && listen(m, 480).left > 0.45f);
    m.stop(loop);
    VF_CHECK(t, listen(m, 480).left > 0.3f); // no click
    for (int i = 0; i < 60; ++i) {
        (void)listen(m, 4800);
    }
    VF_CHECK(t, !m.playing(loop));

    audio::Mixer quiet;
    v.loop = false;
    v.group = audio::Group::Music;
    quiet.set_volume(audio::Group::Music, 0);
    (void)quiet.play(v);
    VF_CHECK(t, listen(quiet, 480).left == 0);
    quiet.set_volume(audio::Group::Music, 1);
    quiet.set_master(0.5f);
    quiet.set_listener({});
    (void)listen(quiet, 4000);
    VF_CHECK(t, std::abs(quiet.take_peak() - 0.25f) < 0.01f && quiet.take_peak() == 0);

    audio::Voice bad;
    VF_CHECK(t, quiet.play(bad) == 0);
    bad = v;
    bad.pitch = NAN;
    VF_CHECK(t, quiet.play(bad) == 0);
}

void many(Runner& t) {
    t.begin("audio: more sounds than places");
    audio::Mixer m;
    m.set_listener({{0, 0, 0}, {1, 0, 0}, true});
    std::vector<u32> ids;
    for (u32 i = 0; i < audio::Mixer::kMaxVoices; ++i) {
        ids.push_back(m.play(at(0, 2 + i * 0.25)));
    }
    VF_CHECK(t, m.count() == audio::Mixer::kMaxVoices);
    VF_CHECK(t, m.play(at(0, 19)) == 0); // quieter than all of them
    const u32 loud = m.play(at(0, 1));
    VF_CHECK(t, loud != 0 && m.playing(loud) && !m.playing(ids.back()) && m.playing(ids.front()));
    const Heard h = listen(m, 2000);
    VF_CHECK(t, h.left <= 1.0f && h.left > 0.9f); // dense, not beyond the range of the card
}

void files(Runner& t) {
    t.begin("audio: wav files");
    std::string bytes, error;
    std::vector<f32> samples;
    u32 channels = 0;
    VF_CHECK(t, platform::file_read_all(std::string(kPack) + "/sounds/hum.wav", &bytes, 1 << 20, &error));
    VF_CHECK(t, platform::audio_decode_wav(bytes, audio::kRate, &samples, &channels, &error));
    VF_CHECK(t, channels == 2 && samples.size() / 2 > 9500 && samples.size() / 2 < 9700);
    for (const usize n : {usize{0}, usize{3}, usize{20}, usize{43}}) {
        error.clear();
        VF_CHECK(t, !platform::audio_decode_wav(std::string_view(bytes).substr(0, n), audio::kRate, &samples,
                                                &channels, &error));
        VF_CHECK(t, !error.empty());
    }
}

void ogg(Runner& t) {
    t.begin("audio: ogg files, whole and piece by piece");
    std::string bytes, error;
    std::vector<f32> whole;
    u32 channels = 0;
    VF_CHECK(t, platform::file_read_all(std::string(kPack) + "/sounds/tune.ogg", &bytes, 1 << 20, &error));
    VF_CHECK(t, platform::audio_decode_ogg(bytes, 22050, &whole, &channels, &error));
    VF_CHECK(t, channels == 1 && whole.size() == 12 * 22050);
    platform::OggInfo info;
    platform::OggFile* o = platform::ogg_open(bytes, &info, &error);
    VF_CHECK(t, o && info.rate == 22050 && info.frames == 12 * 22050);
    if (o) {
        std::vector<f32> pieces, piece(1000);
        for (u32 n = 1000; n == 1000;) {
            n = platform::ogg_read(o, piece.data(), 1000);
            pieces.insert(pieces.end(), piece.begin(), piece.begin() + n);
        }
        VF_CHECK(t, pieces == whole);
        platform::ogg_rewind(o);
        VF_CHECK(t, platform::ogg_read(o, piece.data(), 1000) == 1000 &&
                        std::equal(piece.begin(), piece.end(), whole.begin()));
        platform::ogg_close(o);
    }
    std::vector<f32> resampled;
    VF_CHECK(t, platform::audio_decode_ogg(bytes, audio::kRate, &resampled, &channels, &error) &&
                    std::abs(static_cast<f64>(resampled.size()) - 12.0 * audio::kRate) < 200);
    for (const usize n : {usize{0}, usize{3}, usize{60}, usize{2000}}) {
        VF_CHECK(t, !platform::audio_decode_ogg(std::string_view(bytes).substr(0, n), 22050, &whole,
                                                &channels, &error));
    }
}

void streams(Runner& t) {
    t.begin("audio: a stream is read as it is written");
    auto s = std::make_shared<audio::Stream>(1, audio::kRate / 2);
    audio::Voice v;
    v.stream = s;
    audio::Mixer m;
    const u32 id = m.play(v);
    VF_CHECK(t, listen(m, 480).left == 0 && m.playing(id)); // nothing decoded yet: it waits
    std::vector<f32> ramp(1000);
    for (usize i = 0; i < ramp.size(); ++i) {
        ramp[i] = static_cast<f32>(i) / 2000;
    }
    s->write(ramp.data(), 1000);
    std::vector<f32> out(960);
    m.mix(out.data(), 480);
    VF_CHECK(t, std::abs(out[958] - 479 * 0.5f / 2000) < 1e-3f); // half the rate: half as fast
    VF_CHECK(t, s->room() == audio::Stream::kFrames - 760);
    (void)listen(m, 4800);
    VF_CHECK(t, m.playing(id)); // late, not over
    s->write(ramp.data(), 10);
    s->end();
    (void)listen(m, 480);
    VF_CHECK(t, !m.playing(id));
    m.release_finished();
    VF_CHECK(t, s.use_count() == 2); // v and s
    // Round the end of the ring.
    auto ring = std::make_shared<audio::Stream>(2, audio::kRate);
    std::vector<f32> part(usize{audio::Stream::kFrames} * 2 / 4 * 3, 0.25f);
    const u32 frames = static_cast<u32>(part.size() / 2);
    for (int i = 0; i < 3; ++i) {
        VF_CHECK(t, ring->room() >= frames);
        part[2] = static_cast<f32>(i);
        ring->write(part.data(), frames);
        VF_CHECK(t, ring->sample(ring->read() + 1, 0) == static_cast<f32>(i) &&
                        ring->sample(ring->written() - 1, 1) == 0.25f);
        ring->release(ring->written());
    }
}

void dull_and_echo(Runner& t) {
    t.begin("audio: walls, water and echo");
    auto noise = std::make_shared<audio::Clip>();
    for (u32 i = 0; i < 4800; ++i) { // the highest tone there is
        noise->samples.push_back(i % 2 == 0 ? 0.5f : -0.5f);
    }
    const auto hear = [&](f32 muffle, bool water) {
        audio::Mixer m;
        m.set_listener({{0, 0, 0}, {1, 0, 0}, true, water});
        audio::Voice v = at(0, 3);
        v.clip = noise;
        v.muffle = muffle;
        (void)m.play(v);
        return listen(m, 480).left;
    };
    VF_CHECK(t, hear(0, false) > 0.2f && hear(0.9f, false) < hear(0, false) * 0.2f);
    VF_CHECK(t, hear(0.4f, false) < hear(0, false) && hear(0.4f, false) > hear(0.9f, false));
    VF_CHECK(t, hear(0, true) < hear(0, false) * 0.2f);

    const auto after = [&](f32 echo, audio::Group group) { // the sound is over: what is still heard
        audio::Mixer m;
        m.set_listener({{0, 0, 0}, {1, 0, 0}, true});
        m.set_room({echo, 12});
        (void)listen(m, 480);
        audio::Voice v = at(0, 2);
        v.group = group;
        (void)m.play(v);
        (void)listen(m, 4800 + 600);
        const f32 soon = listen(m, 4800).left;
        (void)listen(m, audio::kRate);
        const f32 later = listen(m, 4800).left;
        VF_CHECK(t, later <= soon * 0.5f);
        (void)listen(m, audio::kRate * 2);
        VF_CHECK(t, listen(m, 4800).left == 0);
        return soon;
    };
    VF_CHECK(t, after(1, audio::Group::Effects) > 0.01f);
    VF_CHECK(t, after(0, audio::Group::Effects) == 0 && after(1, audio::Group::Music) == 0);
}

struct Game {
    std::unique_ptr<VfEngine> holder = std::make_unique<VfEngine>();
    VfEngine& e = *holder;
    Game() {
        e.jobs.start(1);
        e.command_buffer.reset(&e.world, 0, true);
        register_entity_types(e);
    }
    void send(const VfSound& s) {
        e.events.begin_tick(++e.tick);
        e.events.begin_merge(e.tick);
        (void)e.events.append(*e.events.get(e.entities.sound), &s, 1);
        e.events.end_merge();
    }
    VfEntity stand(VfDVec3 pos) {
        VfEntity id = 0;
        const VfTransform t{pos, {}, 1};
        e.world.create(1, &id);
        e.world.set(id, *e.world.component(e.entities.transform), &t);
        return id;
    }
};

void packs(Runner& t) {
    t.begin("audio: packs, events and emitters");
    Game g;
    VfEngine& e = g.e;
    e.args.content = {kPack};
    std::string error;
    VF_CHECK(t, load_sounds(e, &error));
    VF_CHECK(t, e.sounds.defs.size() == 5 && e.sounds.defs.contains(std::string_view("core:knock")));

    const VfEntity hero = g.stand({10, 0, 0}), box = g.stand({13, 0, 0});
    e.view.follow = hero;
    const VfStringId knock = strings::intern("core:knock");
    g.send({{1, 0, 0}, box, knock, 1, 1, 0});
    hear_events(e);
    hear_events(e); // once, however often it is asked
    VF_CHECK(t, e.sounds.played == 1);
    VF_CHECK(t, std::abs(e.sounds.log.back().distance - 4) < 1e-3f && e.sounds.log.back().volume > 0);
    std::string before = e.sounds.log.back().file;
    bool varied = false;
    for (int i = 0; i < 40; ++i) {
        g.send({{10, 0, 0}, 0, knock, 1, 1, 0});
        hear_events(e);
        const PlayedSound& p = e.sounds.log.back();
        VF_CHECK(t, p.file != before); // never twice in a row
        VF_CHECK(t, p.pitch >= 0.9f && p.pitch <= 1.1f);
        varied |= std::abs(p.pitch - 1) > 0.05f;
        before = p.file;
    }
    VF_CHECK(t, varied && e.sounds.played == 41);
    // The last one is a loop: it has no end, so only emitters play it.
    for (const VfStringId id : {strings::intern("core:nothing"), knock, strings::intern("core:hum")}) {
        g.send({{}, id == knock ? VfEntity{12345} : 0, id, 1, 1, 0});
        hear_events(e);
    }
    VF_CHECK(t, e.sounds.played == 41 && e.sounds.warned.size() == 2);
    for (usize i = 0; i < SoundRuntime::kLog + 10; ++i) {
        VF_CHECK(t, play_sound(e, {{}, 0, knock, 1, 1, 0}, &error));
    }
    VF_CHECK(t, e.sounds.log.size() == SoundRuntime::kLog);

    e.args.content = {std::string(kPack) + "/nowhere"};
    VF_CHECK(t, !load_sounds(e, &error) && e.sounds.defs.size() == 5); // the old ones stay
}

} // namespace

void run_audio_tests(vf::test::Runner& t) {
    places(t);
    playing(t);
    many(t);
    files(t);
    ogg(t);
    streams(t);
    dull_and_echo(t);
    packs(t);
}
