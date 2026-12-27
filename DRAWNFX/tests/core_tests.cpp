#include "Renderer.h"
#include "Vocoder.h"
#include <chrono>
#include <cmath>
#include <cstdio>

using namespace dfx;
static int failures = 0;
#define CHECK(cond, ...) do { if (! (cond)) { ++failures; std::printf ("FAIL line %d: ", __LINE__); std::printf (__VA_ARGS__); std::printf ("\n"); } } while (0)

static double freqOf (const std::vector<float>& v, int a, int b, double sr)
{
    int crossings = 0, first = -1, last = -1;
    for (int i = a + 1; i < b; ++i)
        if (v[(size_t) i - 1] < 0 && v[(size_t) i] >= 0) { if (first < 0) first = i; else ++crossings; last = i; }
    return crossings > 0 ? crossings * sr / (last - first) : 0;
}
static double rms (const std::vector<float>& v, int a, int b)
{
    double s = 0; for (int i = a; i < b; ++i) s += (double) v[(size_t) i] * v[(size_t) i];
    return std::sqrt (s / (b - a));
}

int main()
{
    const double sr = 48000;
    Audio in; in.sampleRate = sr;
    for (auto& c : in.ch) c.resize (96000);
    for (int i = 0; i < 96000; ++i)
        in.ch[0][(size_t) i] = in.ch[1][(size_t) i] = (float) (0.4 * std::sin (2 * 3.141592653589793 * 220 * i / sr));

    // Vocoder pitch accuracy and level
    for (double st : { -12.0, -7.0, 0.0, 7.0, 12.0 })
    {
        VocoderSettings s;
        s.readPos = [] (double t) { return 24000 + t; };
        s.pitchRatio = [st] (double) { return std::pow (2.0, st / 12); };
        s.formantRatio = [st] (double) { return std::pow (2.0, st / 12); };
        const auto o = vocode (in.ch[0], 48000, sr, s);
        const double f = freqOf (o, 8000, 40000, sr), expect = 220 * std::pow (2.0, st / 12);
        const double level = rms (o, 8000, 40000) / rms (in.ch[0], 0, 48000);
        std::printf ("shift %+3.0f st: %.1f Hz (expect %.1f), level %.2f\n", st, f, expect, level);
        CHECK (std::abs (f - expect) < expect * 0.02, "pitch");
        CHECK (level > 0.7 && level < 1.3, "level");
    }

    // Every effect: changes the region, leaves the rest bit-identical, finite, no clipping, no edge clicks.
    for (int t = 0; t < kNumEffects; ++t)
    {
        Region r; r.id = 1; r.type = (FxType) t; r.start = 24000; r.end = 72000; r.params = defaultParams (r.type);
        Audio out;
        const auto t0 = std::chrono::steady_clock::now();
        CHECK (render (in, { r }, {}, out), "render");
        const double ms = std::chrono::duration<double, std::milli> (std::chrono::steady_clock::now() - t0).count();
        double diff = 0, peak = 0, jump = 0; bool finite = true;
        for (int c = 0; c < 2; ++c)
            for (int i = 0; i < 96000; ++i)
            {
                const float v = out.ch[(size_t) c][(size_t) i];
                const bool hasTail = r.type == FxType::Demon || r.type == FxType::Angel;
                if (i < 24000 || (i >= 72000 && ! hasTail)) CHECK (v == in.ch[(size_t) c][(size_t) i], "%s changed outside at %d", fxSpec (r.type).name, i);
                finite = finite && std::isfinite (v);
                diff += std::abs (v - in.ch[(size_t) c][(size_t) i]);
                peak = std::max (peak, (double) std::abs (v));
                for (int edge : { 24000, 72000 })
                    if (std::abs (i - edge) < 48) jump = std::max (jump, (double) std::abs (v - out.ch[(size_t) c][(size_t) i - 1]));
                if (failures > 20) return 1;
            }
        std::printf ("%-8s diff %8.1f  peak %.2f  edge step %.3f  %.0f ms per 1 s region\n", fxSpec (r.type).name, diff, peak, jump, ms);
        CHECK (finite, "nan"); CHECK (diff > 100, "%s inaudible", fxSpec (r.type).name);
        CHECK (peak <= 1.0, "clip"); CHECK (jump < 0.05, "%s click", fxSpec (r.type).name);

        // Every parameter must change the sound.
        const auto& spec = fxSpec (r.type);
        for (int p = 0; p < spec.numParams; ++p)
        {
            auto r2 = r;
            const auto& ps = spec.params[(size_t) p];
            r2.params[(size_t) p] = std::abs (ps.max - ps.def) > std::abs (ps.def - ps.min) ? ps.max : ps.min;
            Audio o2; render (in, { r2 }, {}, o2);
            double d = 0;
            for (int c = 0; c < 2; ++c) for (int i = 24000; i < 72000; ++i) d += std::abs (o2.ch[(size_t) c][(size_t) i] - out.ch[(size_t) c][(size_t) i]);
            CHECK (d > 1.0, "%s param %s has no effect (%.3f)", spec.name, ps.name, d);
        }
    }

    // Demon / Angel: stereo width, level close to the original, tail only when Space > 0.
    for (FxType t : { FxType::Demon, FxType::Angel })
    {
        Region r; r.type = t; r.start = 12000; r.end = 36000; r.params = defaultParams (t);
        Audio o; render (in, { r }, {}, o);
        double width = 0;
        for (int i = 14000; i < 34000; ++i) width += std::abs (o.ch[0][(size_t) i] - o.ch[1][(size_t) i]);
        const double level = rms (o.ch[0], 14000, 34000) / rms (in.ch[0], 14000, 34000);
        double tail = 0;
        for (int i = 37000; i < 45000; ++i) tail += std::abs (o.ch[0][(size_t) i] - in.ch[0][(size_t) i]);
        std::printf ("%-6s width %.0f  level %.2f  tail %.0f\n", fxSpec (t).name, width, level, tail);
        CHECK (width > 100, "stereo"); CHECK (level > 0.6 && level < 1.6, "level"); CHECK (tail > 1, "tail");
        r.params[5] = 0; Audio o2; render (in, { r }, {}, o2);
        for (int i = 36000; i < 96000; ++i) if (o2.ch[0][(size_t) i] != in.ch[0][(size_t) i]) { CHECK (false, "tail with space 0"); break; }
    }

    // Model: merge, erase split, undo/redo
    Document d;
    Region r; r.type = FxType::Phone; r.params = defaultParams (r.type);
    d.beginEdit(); r.start = 0; r.end = 100; d.paint (r);
    d.beginEdit(); r.start = 80; r.end = 200; d.paint (r);
    CHECK (d.regions().size() == 1 && d.regions()[0].end == 200, "merge");
    d.beginEdit(); d.erase (50, 60, 5);
    CHECK (d.regions().size() == 2, "split");
    d.undo(); CHECK (d.regions().size() == 1, "undo");
    d.redo(); CHECK (d.regions().size() == 2, "redo");

    // Syllable detection: two tone bursts with silence between
    Audio b = in;
    for (auto& c : b.ch) for (int i = 30000; i < 50000; ++i) c[(size_t) i] = 0;
    std::int64_t s = 0, e = 0;
    findSyllable (b, 60000, s, e);
    std::printf ("syllable: %lld .. %lld\n", (long long) s, (long long) e);
    CHECK (std::llabs (s - 50000) < 600 && e > 95000, "syllable");

    std::printf (failures == 0 ? "ALL CORE TESTS PASSED\n" : "%d FAILURES\n", failures);
    return failures == 0 ? 0 : 1;
}
