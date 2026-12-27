// Drives the real processor the way a host would and checks the results.
#include "Editor.h"
#include "Presets.h"
#include <cstdio>
#include <cstdlib>
#include <new>

static std::atomic<bool> countAllocations { false };
static std::atomic<int> allocations { 0 };
static thread_local bool onAudioThread = false;
void* operator new (std::size_t n)
{
    if (onAudioThread && countAllocations) ++allocations;
    if (void* p = std::malloc (n ? n : 1)) return p;
    throw std::bad_alloc();
}
void operator delete (void* p) noexcept { std::free (p); }
void operator delete (void* p, std::size_t) noexcept { std::free (p); }

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter();

static int failures = 0;
#define CHECK(c, msg) do { if (! (c)) { ++failures; std::printf ("FAIL line %d: %s\n", __LINE__, msg); } } while (0)

struct Host : juce::AudioPlayHead {
    bool playing = false; juce::int64 time = 0; double sr = 48000;
    juce::Optional<PositionInfo> getPosition() const override
    {
        PositionInfo p;
        p.setIsPlaying (playing);
        p.setTimeInSamples (time);
        p.setBpm (140.0);
        p.setPpqPosition (time / sr * 140.0 / 60.0);
        p.setTimeSignature (TimeSignature { 4, 4 });
        return p;
    }
};

// A voice-like test signal: harmonics with syllable-shaped amplitude.
static float voice (juce::int64 i)
{
    const double t = i / 48000.0;
    const double syl = std::fmod (t, 0.45) / 0.45;
    const double env = syl < 0.72 ? std::pow (std::sin (syl / 0.72 * 3.14159265), 0.6) : 0.0;
    const double f0 = 170 + 30 * std::sin (t * 2.1) + 3 * std::sin (t * 31);
    static double phase = 0;
    phase += 6.2831853 * f0 / 48000.0;
    double s = 0;
    for (int h = 1; h <= 18; ++h) s += std::sin (phase * h) * (1.0 / h) * (1.0 + 2.0 * std::exp (-std::pow ((h * f0 - 800) / 350.0, 2)));
    return (float) (0.17 * env * s);
}

template <typename T>
static juce::AudioBuffer<T> run (DrawnFxProcessor& p, Host& host, int blocks, juce::int64 from)
{
    juce::AudioBuffer<T> all (2, blocks * 256), b (2, 256);
    juce::MidiBuffer midi;
    for (int k = 0; k < blocks; ++k)
    {
        host.time = from + k * 256;
        for (int i = 0; i < 256; ++i)
        {
            const float v = voice (host.time + i);
            b.setSample (0, i, (T) v); b.setSample (1, i, (T) v);
        }
        onAudioThread = true; countAllocations = true;
        p.processBlock (b, midi);
        countAllocations = false; onAudioThread = false;
        for (int c = 0; c < 2; ++c) all.copyFrom (c, k * 256, b, c, 0, 256);
    }
    return all;
}

static void settle (DrawnFxProcessor& p)
{
    for (int i = 0; i < 2000 && p.isRendering(); ++i) juce::Thread::sleep (10);
    p.pump();
}

int main (int argc, char** argv)
{
    juce::ScopedJuceInitialiser_GUI init;
    std::unique_ptr<DrawnFxProcessor> p (static_cast<DrawnFxProcessor*> (createPluginFilter()));
    Host host;
    p->setPlayHead (&host);
    p->setRateAndBufferSizeDetails (48000, 256);
    p->prepareToPlay (48000, 256);

    // Capture waits for the transport and records exactly what came in.
    p->toggleCapture();
    run<float> (*p, host, 4, 0);
    CHECK (p->isArmed(), "armed until the host plays");
    host.playing = true;
    const juce::int64 start = 96000;
    run<float> (*p, host, 750, start); // 4 s
    host.playing = false;
    run<float> (*p, host, 1, 0);
    p->pump();
    const auto take = p->getTake();
    CHECK (take.audio != nullptr && take.audio->size() == 750 * 256, "take length");
    CHECK (take.hostStart == start, "host start");
    settle (*p);

    auto add = [&] (dfx::FxType t, double from, double to)
    {
        p->undoPoint();
        p->edit ([&] (dfx::Document& d, Settings& s)
        {
            d.paint ({ 0, t, (juce::int64) (from * 48000), (juce::int64) (to * 48000), 12.0f, 1.0f, s.fx[(size_t) t] });
        });
    };
    add (dfx::FxType::Stutter, 0.45, 0.78);
    add (dfx::FxType::Reverse, 1.35, 1.68);
    add (dfx::FxType::Demon, 1.8, 2.55);
    add (dfx::FxType::Phone, 2.2, 2.9);
    add (dfx::FxType::Angel, 3.15, 3.5);
    settle (*p);
    const auto proc = p->getProcessed();

    // Synced playback plays the processed take; untouched parts stay identical.
    host.playing = true;
    const auto out = run<float> (*p, host, 750, start);
    double diffIn = 0, diffOut = 0, maxErr = 0;
    for (int i = 2048; i < 750 * 256; ++i)
    {
        const float o = out.getSample (0, i);
        maxErr = std::max (maxErr, (double) std::abs (o - proc->ch[0][(size_t) i]));
        const double d = std::abs (o - take.audio->ch[0][(size_t) i]);
        if (i > 0.45 * 48000 && i < 0.78 * 48000) diffIn += d;
        if (i < 0.4 * 48000 && i > 2048) diffOut += d;
    }
    CHECK (maxErr < 1.0e-5, "playback equals render");
    CHECK (diffIn > 10, "effect audible");
    CHECK (diffOut < 0.01, "outside unchanged");

    // A/B returns the original; 64-bit path works.
    p->auditionOriginal = true;
    host.playing = false;
    run<double> (*p, host, 20, 0);
    host.playing = true;
    const auto orig = run<double> (*p, host, 300, start);
    double e = 0;
    for (int i = 4096; i < 300 * 256; ++i) e = std::max (e, std::abs (orig.getSample (0, i) - take.audio->ch[0][(size_t) i]));
    CHECK (e < 1.0e-5, "A/B original");
    p->auditionOriginal = false;
    host.playing = false;

    // Internal transport.
    p->seek (0); p->play();
    run<float> (*p, host, 40, 0);
    CHECK (p->isPlayingInternal() && p->playhead() > 8000, "internal play");
    p->stop();
    run<float> (*p, host, 10, 0);
    CHECK (! p->isPlayingInternal(), "stop");
    CHECK (allocations == 0, "no allocation on the audio thread");
    std::printf ("audio-thread allocations: %d\n", allocations.load());

    // Undo / redo.
    const auto n = p->getRegions().size();
    p->undo(); CHECK (p->getRegions().size() == n - 1, "undo");
    p->redo(); CHECK (p->getRegions().size() == n, "redo");

    // Project save and reload.
    juce::MemoryBlock state;
    p->getStateInformation (state);
    std::unique_ptr<DrawnFxProcessor> q (static_cast<DrawnFxProcessor*> (createPluginFilter()));
    q->prepareToPlay (48000, 256);
    q->setStateInformation (state.getData(), (int) state.getSize());
    settle (*q);
    const auto t2 = q->getTake();
    CHECK (t2.audio != nullptr && t2.audio->size() == take.audio->size() && t2.hostStart == start, "state audio");
    CHECK (q->getRegions().size() == n, "state regions");
    double err = 0;
    if (t2.audio != nullptr)
        for (int i = 0; i < t2.audio->size(); ++i) err = std::max (err, (double) std::abs (t2.audio->ch[0][(size_t) i] - take.audio->ch[0][(size_t) i]));
    CHECK (err < 1.0e-5, "state audio accuracy");
    std::printf ("state size: %.1f KB\n", state.getSize() / 1024.0);

    // Presets round-trip.
    Settings s, s2; float mix = 0.5f, mix2 = 0;
    s.fx[0][0] = 3.5f;
    CHECK (presets::fromXml (*presets::toXml (s, mix), s2, mix2) && s2.fx[0][0] == 3.5f && mix2 == 0.5f, "preset");

    // Editor screenshot.
    if (argc > 1)
    {
        settle (*p);
        std::unique_ptr<juce::AudioProcessorEditor> ed (p->createEditor());
        p->seek ((juce::int64) (1.1 * 48000));
        run<float> (*p, host, 1, 0);
        ed->setSize (1120, 720);
        const auto img = ed->createComponentSnapshot (ed->getLocalBounds(), true, 1.0f);
        juce::File f (juce::String::fromUTF8 (argv[1]));
        f.deleteFile();
        juce::FileOutputStream os (f);
        juce::PNGImageFormat().writeImageToStream (img, os);
    }

    std::printf (failures == 0 ? "ALL PLUGIN TESTS PASSED\n" : "%d FAILURES\n", failures);
    return failures == 0 ? 0 : 1;
}
