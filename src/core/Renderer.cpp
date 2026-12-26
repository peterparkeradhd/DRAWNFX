#include "Renderer.h"
#include "Vocoder.h"
#include <cmath>

namespace dfx {
namespace {

constexpr double kPi = 3.14159265358979323846;
using Vec = std::vector<float>;

double ratio (double semitones) { return std::pow (2.0, semitones / 12.0); }

struct Biquad {
    double b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0, z1 = 0, z2 = 0;
    enum Type { LowPass, HighPass, Peak, HighShelf };

    void set (Type type, double sr, double f, double q, double gainDb = 0)
    {
        f = std::clamp (f, 10.0, sr * 0.45);
        const double w = 2 * kPi * f / sr, c = std::cos (w), al = std::sin (w) / (2 * q);
        const double A = std::pow (10.0, gainDb / 40.0);
        double n0, n1, n2, d0, d1, d2;
        if (type == LowPass)       { n0 = (1 - c) / 2; n1 = 1 - c;    n2 = n0; d0 = 1 + al; d1 = -2 * c; d2 = 1 - al; }
        else if (type == HighPass) { n0 = (1 + c) / 2; n1 = -(1 + c); n2 = n0; d0 = 1 + al; d1 = -2 * c; d2 = 1 - al; }
        else if (type == Peak)     { n0 = 1 + al * A; n1 = -2 * c; n2 = 1 - al * A; d0 = 1 + al / A; d1 = -2 * c; d2 = 1 - al / A; }
        else
        {
            const double k = 2 * std::sqrt (A) * al;
            n0 = A * ((A + 1) + (A - 1) * c + k); n1 = -2 * A * ((A - 1) + (A + 1) * c); n2 = A * ((A + 1) + (A - 1) * c - k);
            d0 = (A + 1) - (A - 1) * c + k;       d1 = 2 * ((A - 1) - (A + 1) * c);      d2 = (A + 1) - (A - 1) * c - k;
        }
        b0 = n0 / d0; b1 = n1 / d0; b2 = n2 / d0; a1 = d1 / d0; a2 = d2 / d0;
    }

    float tick (float x)
    {
        const double y = b0 * x + z1;
        z1 = b1 * x - a1 * y + z2;
        z2 = b2 * x - a2 * y;
        return (float) y;
    }
};

float lerpAt (const Vec& v, double pos)
{
    if (v.empty()) return 0.0f;
    pos = std::clamp (pos, 0.0, (double) v.size() - 1);
    const auto i = (size_t) pos;
    const auto j = std::min (i + 1, v.size() - 1);
    return v[i] + (float) (pos - (double) i) * (v[j] - v[i]);
}

// Raised-cosine fade at both ends of [0, len).
float edgeGain (int i, int len, int fadeIn, int fadeOut)
{
    float g = 1.0f;
    if (i < fadeIn)        g *= (float) (0.5 - 0.5 * std::cos (kPi * (i + 0.5) / fadeIn));
    if (len - 1 - i < fadeOut) g *= (float) (0.5 - 0.5 * std::cos (kPi * (len - 1 - i + 0.5) / fadeOut));
    return g;
}

// Saturation with unity gain for small signals relative to a typical vocal level.
void saturate (Vec& v, float amount)
{
    if (amount <= 0) return;
    const float drive = 1.0f + amount * 7.0f;
    const float makeup = 0.5f / std::tanh (0.5f * drive);
    for (auto& x : v) x = (1 - amount) * x + amount * std::tanh (x * drive) * makeup;
}

Vec slice (const Vec& v, int s, int len) { return Vec (v.begin() + s, v.begin() + s + len); }

struct Ctx {
    const Vec& in; // full channel, current state of the chain
    int start, len, channel;
    double sr, bpm;
    float depth; // global intensity
    const std::atomic<bool>* cancel;
};

Vec shifted (const Ctx& c, double pitchSt, double formantSt)
{
    VocoderSettings s;
    s.cancel = c.cancel;
    s.readPos      = [start = c.start] (double t) { return start + t; };
    s.pitchRatio   = [r = ratio (pitchSt)] (double) { return r; };
    s.formantRatio = [r = ratio (formantSt)] (double) { return r; };
    return vocode (c.in, c.len, c.sr, s);
}

int noteLength (const Ctx& c, float index)
{
    const int i = std::clamp ((int) std::lround (index), 0, kNumNotes - 1);
    return std::max (32, (int) (c.sr * 60.0 / std::max (20.0, c.bpm) * kNoteBeats[i]));
}

Vec throat (const Ctx& c, const Params& p)
{
    const double formant = p[0] * c.depth;
    Vec out = shifted (c, 0, formant);
    const float res = p[1] * c.depth, growl = p[2] * c.depth;
    if (res > 0)
    {
        Biquad peak; // throat cavity resonance follows the formant shift
        peak.set (Biquad::Peak, c.sr, 800.0 * ratio (formant), 2.5, res * 9.0);
        for (auto& x : out) x = peak.tick (x) * (1.0f - 0.3f * res);
    }
    if (growl > 0)
    {
        for (int i = 0; i < c.len; ++i)
        {
            const double t = i / c.sr;
            const double m = std::sin (2 * kPi * 68.0 * t + 1.5 * std::sin (2 * kPi * 11.0 * t));
            out[(size_t) i] *= (float) (1.0 - growl * 0.6 * (0.5 + 0.5 * m));
        }
        saturate (out, growl * 0.5f);
    }
    return out;
}

Vec reverse (const Ctx& c, const Params& p)
{
    const int slices = std::clamp ((int) std::lround (p[0]), 1, 16);
    const Vec dry = slice (c.in, c.start, c.len);
    Vec out (dry.size());
    for (int s = 0; s < slices; ++s)
    {
        const int a = (int) ((long long) c.len * s / slices), b = (int) ((long long) c.len * (s + 1) / slices);
        const int n = b - a;
        const int fin  = std::min (n / 2, std::max (1, (int) (p[1] * 0.001 * c.sr)));
        const int fout = std::min (n / 2, std::max (1, (int) (p[2] * 0.001 * c.sr)));
        for (int i = 0; i < n; ++i)
            out[(size_t) (a + i)] = dry[(size_t) (b - 1 - i)] * edgeGain (i, n, fin, fout);
    }
    return out;
}

Vec stutter (const Ctx& c, const Params& p)
{
    const Vec dry = slice (c.in, c.start, c.len);
    const int step = std::min (noteLength (c, p[0]), std::max (1, c.len));
    const Vec grain = slice (dry, 0, step);
    const int repeats = (c.len + step - 1) / step;
    const float decay = p[1] * c.depth;
    const int fade = std::min (step / 4, (int) (0.003 * c.sr) + 1);
    Vec out ((size_t) c.len, 0.0f);
    for (int k = 0; k < repeats; ++k)
    {
        const double speed = ratio (std::clamp (p[2] * c.depth * k, -24.0f, 24.0f));
        const float gain = std::pow (1.0f - decay * 0.6f, (float) k);
        const int readable = std::max (8, std::min (step, (int) (step / speed)));
        for (int i = 0; i < step && k * step + i < c.len; ++i)
        {
            const int j = i % readable; // loop inside the slice when pitched up
            out[(size_t) (k * step + i)] = lerpAt (grain, j * speed) * gain
                                           * edgeGain (j, readable, std::min (fade, readable / 2), std::min (fade, readable / 2));
        }
    }
    return out;
}

Vec tape (const Ctx& c, const Params& p)
{
    const float wow = p[1] * c.depth, flutter = p[2] * c.depth, stop = p[4] * c.depth;
    Vec src = std::abs (p[3] * c.depth) > 0.01f ? shifted (c, p[3] * c.depth, p[3] * c.depth) : slice (c.in, c.start, c.len);
    Vec out (src.size());
    const int stopLen = (int) (stop * c.len);
    const int stopStart = c.len - stopLen;
    for (int i = 0; i < c.len; ++i)
    {
        const double t = i / c.sr;
        double pos = i;
        if (i > stopStart && stopLen > 0)
        {
            // Speed falls linearly from 1 to 0; position is its integral.
            const double x = (double) (i - stopStart);
            pos = stopStart + x - 0.5 * x * x / stopLen;
        }
        pos += wow * 0.0040 * c.sr * std::sin (2 * kPi * 0.8 * t)
             + flutter * 0.0005 * c.sr * std::sin (2 * kPi * 9.3 * t + 0.7 * c.channel);
        float v = lerpAt (src, pos);
        if (i > stopStart && stopLen > 0)
            v *= (float) std::min (1.0, 4.0 * (c.len - i) / (double) stopLen);
        out[(size_t) i] = v;
    }
    const float sat = p[0] * c.depth;
    saturate (out, sat);
    Biquad lp;
    lp.set (Biquad::LowPass, c.sr, 18000.0 - 10000.0 * sat, 0.707);
    for (auto& x : out) x = lp.tick (x);
    return out;
}

Vec voice (const Ctx& c, const Params& p, bool angel)
{
    Vec out = shifted (c, p[0] * c.depth, p[1] * c.depth);
    saturate (out, p[2] * c.depth);
    Biquad f;
    if (angel) f.set (Biquad::HighShelf, c.sr, 6000, 0.707, 4.0 * c.depth);
    else       f.set (Biquad::Peak, c.sr, 140, 0.8, 4.0 * c.depth);
    for (auto& x : out) x = f.tick (x);
    return out;
}

Vec doubler (const Ctx& c, const Params& p)
{
    const Vec dry = slice (c.in, c.start, c.len);
    const double cents = p[1] / 100.0 * c.depth;
    const Vec up = shifted (c, cents, 0), down = shifted (c, -cents, 0);
    const float width = p[2];
    const int d1 = (int) (p[0] * 0.001 * c.sr), d2 = (int) (p[0] * 1.45 * 0.001 * c.sr);
    const bool left = c.channel == 0;
    const float g1 = (left ? 0.5f + 0.5f * width : 0.5f - 0.5f * width) * c.depth;
    const float g2 = (left ? 0.5f - 0.5f * width : 0.5f + 0.5f * width) * c.depth;
    Vec out (dry.size());
    for (int i = 0; i < c.len; ++i)
    {
        float v = dry[(size_t) i];
        if (i >= d1) v += g1 * up[(size_t) (i - d1)];
        if (i >= d2) v += g2 * down[(size_t) (i - d2)];
        out[(size_t) i] = v * 0.7f;
    }
    return out;
}

Vec phone (const Ctx& c, const Params& p)
{
    Vec out = slice (c.in, c.start, c.len);
    Biquad hp1, hp2, lp1, lp2, mid;
    hp1.set (Biquad::HighPass, c.sr, p[0], 0.541); hp2.set (Biquad::HighPass, c.sr, p[0], 1.307);
    lp1.set (Biquad::LowPass,  c.sr, p[1], 0.541); lp2.set (Biquad::LowPass,  c.sr, p[1], 1.307);
    mid.set (Biquad::Peak, c.sr, 1700, 1.0, 5.0);
    for (auto& x : out) x = mid.tick (hp2.tick (hp1.tick (x)));
    saturate (out, p[2] * c.depth);
    for (auto& x : out) x = lp2.tick (lp1.tick (x));
    return out;
}

Vec rise (const Ctx& c, const Params& p)
{
    const double target = p[0] * c.depth, curve = p[2];
    const int len = c.len;
    auto shape = [len, curve] (double t) { return std::pow (std::clamp (t / std::max (1, len - 1), 0.0, 1.0), curve); };
    VocoderSettings s;
    s.cancel = c.cancel;
    s.readPos      = [start = c.start] (double t) { return start + t; };
    s.pitchRatio   = [=] (double t) { return ratio (target * shape (t)); };
    s.formantRatio = [] (double) { return 1.0; };
    Vec out = vocode (c.in, c.len, c.sr, s);
    const double startDb = p[1] * c.depth, endDb = 3.0 * c.depth;
    for (int i = 0; i < len; ++i)
        out[(size_t) i] *= (float) std::pow (10.0, (startDb + (endDb - startDb) * shape (i)) / 20.0);
    return out;
}

Vec chop (const Ctx& c, const Params& p)
{
    Vec out = slice (c.in, c.start, c.len);
    const int step = noteLength (c, p[0]);
    const int on = std::max (16, (int) (step * p[1]));
    const int fade = std::min (on / 2, std::max (1, (int) (p[2] * 0.001 * c.sr)));
    for (int i = 0; i < c.len; ++i)
    {
        const int j = i % step;
        const float g = j < on ? edgeGain (j, on, fade, fade) : 0.0f;
        out[(size_t) i] *= 1.0f - c.depth * (1.0f - g);
    }
    return out;
}

// Deterministic noise in [0, 1) so renders are reproducible.
double hash01 (long long n)
{
    const double x = std::sin ((double) n * 12.9898) * 43758.5453;
    return x - std::floor (x);
}

Vec freeze (const Ctx& c, const Params& p)
{
    const Vec dry = slice (c.in, c.start, c.len);
    const double at = p[0] * std::max (0, c.len - 1);
    const double span = p[1] * 0.001 * c.sr;
    const double movement = p[2];
    const int hop = (c.sr > 60000 ? 4096 : 2048) / 8;

    VocoderSettings s;
    s.cancel = c.cancel;
    s.readPos = [=, start = c.start] (double t)
    {
        const double drift = 0.5 + 0.5 * std::sin (2 * kPi * t / std::max (1.0, span * 3.0));
        const double jitter = hash01 ((long long) (t / hop)) - 0.5;
        return start + at + span * movement * (drift + 0.3 * jitter);
    };
    s.pitchRatio = [] (double) { return 1.0; };
    s.formantRatio = [] (double) { return 1.0; };
    Vec frozen = vocode (c.in, c.len, c.sr, s);

    const int xf = std::max (1, (int) (0.020 * c.sr));
    Vec out = dry;
    for (int i = (int) at; i < c.len; ++i)
    {
        const float a = (float) std::min (1.0, (i - at) / (double) xf) * c.depth;
        out[(size_t) i] = dry[(size_t) i] * (1 - a) + frozen[(size_t) i] * a;
    }
    return out;
}

Vec warp (const Ctx& c, const Params& p)
{
    const double speed = 1.0 + (p[0] - 1.0) * c.depth;
    const double pitch = p[1] * c.depth, wobble = p[2] * c.depth, rate = p[3], formant = p[4] * c.depth;
    VocoderSettings s;
    s.cancel = c.cancel;
    s.readPos = [start = c.start, len = c.len, speed] (double t)
    {
        return start + std::fmod (t * speed, (double) std::max (1, len)); // loops when faster than 1x
    };
    s.pitchRatio = [=, sr = c.sr] (double t) { return ratio (pitch + wobble * 3.0 * std::sin (2 * kPi * rate * t / sr)); };
    s.formantRatio = [r = ratio (formant)] (double) { return r; };
    return vocode (c.in, c.len, c.sr, s);
}

Vec process (const Ctx& c, const Region& r)
{
    const auto& p = r.params;
    switch (r.type)
    {
        case FxType::Throat:  return throat (c, p);
        case FxType::Reverse: return reverse (c, p);
        case FxType::Stutter: return stutter (c, p);
        case FxType::Tape:    return tape (c, p);
        case FxType::Demon:   return voice (c, p, false);
        case FxType::Angel:   return voice (c, p, true);
        case FxType::Double:  return doubler (c, p);
        case FxType::Phone:   return phone (c, p);
        case FxType::Rise:    return rise (c, p);
        case FxType::Chop:    return chop (c, p);
        case FxType::Freeze:  return freeze (c, p);
        case FxType::Warp:    return warp (c, p);
    }
    return slice (c.in, c.start, c.len);
}

// Transparent below the knee, never exceeds 1.0 above it.
float softClip (float x)
{
    constexpr float knee = 0.9f;
    const float a = std::abs (x);
    if (a <= knee) return x;
    return std::copysign (knee + (1 - knee) * std::tanh ((a - knee) / (1 - knee)), x);
}

} // namespace

bool render (const Audio& original, const std::vector<Region>& regions, const Globals& g, Audio& out,
             const std::atomic<bool>* cancel)
{
    out = original;
    const int total = original.size();
    std::vector<char> touched ((size_t) total, 0);

    for (const auto& r : regions)
    {
        const int start = (int) std::clamp<std::int64_t> (r.start, 0, total);
        const int end   = (int) std::clamp<std::int64_t> (r.end, 0, total);
        const int len = end - start;
        if (len < 16) continue;

        const auto& spec = fxSpec (r.type);
        float blend = std::clamp (r.params[(size_t) spec.numParams - 1], 0.0f, 1.0f) // Mix is always last
                      * std::clamp (r.amount, 0.0f, 1.0f);
        if (r.type == FxType::Reverse || r.type == FxType::Stutter || r.type == FxType::Phone)
            blend *= g.intensity; // effects without a continuous depth parameter

        const int fade = std::clamp ((int) (std::max (2.0f, r.fadeMs) * 0.001 * original.sampleRate), 1, len / 2);
        const bool mono = out.ch[0] == out.ch[1] && r.type != FxType::Double && r.type != FxType::Tape;

        std::array<Vec, 2> wet;
        for (int ch = 0; ch < 2; ++ch)
        {
            if (cancel != nullptr && cancel->load()) return false;
            if (ch == 1 && mono) { wet[1] = wet[0]; continue; }
            const Ctx c { out.ch[(size_t) ch], start, len, ch, original.sampleRate, g.bpm, g.intensity, cancel };
            wet[(size_t) ch] = process (c, r);
        }
        if (cancel != nullptr && cancel->load()) return false;

        for (int ch = 0; ch < 2; ++ch)
            for (int i = 0; i < len; ++i)
            {
                const float w = blend * edgeGain (i, len, fade, fade);
                auto& d = out.ch[(size_t) ch][(size_t) (start + i)];
                d += w * (wet[(size_t) ch][(size_t) i] - d);
            }
        std::fill (touched.begin() + start, touched.begin() + end, (char) 1);
    }

    for (int ch = 0; ch < 2; ++ch)
        for (int i = 0; i < total; ++i)
            if (touched[(size_t) i])
            {
                const float dry = original.ch[(size_t) ch][(size_t) i];
                auto& d = out.ch[(size_t) ch][(size_t) i];
                d = softClip (dry + g.mix * (d - dry));
            }
    return true;
}

void findSyllable (const Audio& a, std::int64_t pos, std::int64_t& start, std::int64_t& end)
{
    const int hop = std::max (1, (int) (a.sampleRate * 0.005));
    const int frames = a.size() / hop;
    if (frames < 2) { start = 0; end = a.size(); return; }

    std::vector<float> env ((size_t) frames);
    for (int f = 0; f < frames; ++f)
    {
        double e = 0;
        for (int i = f * hop; i < (f + 1) * hop; ++i)
        {
            const float m = 0.5f * (a.ch[0][(size_t) i] + a.ch[1][(size_t) i]);
            e += (double) m * m;
        }
        env[(size_t) f] = (float) std::sqrt (e / hop);
    }
    Vec smooth = env;
    for (int f = 1; f + 1 < frames; ++f) smooth[(size_t) f] = (env[(size_t) f - 1] + env[(size_t) f] + env[(size_t) f + 1]) / 3.0f;

    const int c = (int) std::clamp<std::int64_t> (pos / hop, 0, frames - 1);
    float peak = 0;
    for (int f = std::max (0, c - 20); f < std::min (frames, c + 21); ++f) peak = std::max (peak, smooth[(size_t) f]);
    const float threshold = std::max (0.004f, peak * 0.18f);

    // Walk outwards until the level drops below the threshold (gap between syllables).
    int l = c, r = c;
    while (l > 0 && smooth[(size_t) l - 1] >= threshold) --l;
    while (r + 1 < frames && smooth[(size_t) r + 1] >= threshold) ++r;
    if (r - l < 12) { l = std::max (0, c - 12); r = std::min (frames - 1, c + 12); }
    start = (std::int64_t) l * hop;
    end   = std::min<std::int64_t> (a.size(), (std::int64_t) (r + 1) * hop);
}

} // namespace dfx
