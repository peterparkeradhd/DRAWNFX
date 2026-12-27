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

// Deterministic noise in [0, 1) so renders are reproducible.
double hash01 (long long n)
{
    const double x = std::sin ((double) n * 12.9898) * 43758.5453;
    return x - std::floor (x);
}

using Stereo = std::array<Vec, 2>;

void filter (Vec& v, Biquad::Type type, double sr, double f, double q, double gainDb = 0)
{
    Biquad b;
    b.set (type, sr, f, q, gainDb);
    for (auto& x : v) x = b.tick (x);
}

// Damped comb/allpass reverb (Freeverb topology). Returns the wet signal only,
// including `tail` samples that ring out after the input has ended.
Stereo reverb (const Stereo& in, int tail, double sr, double decaySeconds, float damp, double lowCut)
{
    static constexpr int combs[] = { 1116, 1188, 1277, 1356, 1422, 1491, 1557, 1617 };
    static constexpr int alls[]  = { 556, 441, 341, 225 };
    const int len = (int) in[0].size(), total = len + tail;
    Vec send ((size_t) total, 0.0f);
    for (int i = 0; i < len; ++i) send[(size_t) i] = 0.5f * (in[0][(size_t) i] + in[1][(size_t) i]);
    filter (send, Biquad::HighPass, sr, lowCut, 0.707);

    Stereo out;
    for (int ch = 0; ch < 2; ++ch)
    {
        auto& o = out[(size_t) ch];
        o.assign ((size_t) total, 0.0f);
        const int spread = ch * 23;
        for (int base : combs)
        {
            const int d = std::max (1, (int) ((base + spread) * sr / 44100.0));
            const float fb = (float) std::pow (10.0, -3.0 * d / (decaySeconds * sr));
            Vec line ((size_t) d, 0.0f);
            float low = 0;
            for (int i = 0, p = 0; i < total; ++i, p = (p + 1) % d)
            {
                const float y = line[(size_t) p];
                low = y * (1 - damp) + low * damp;
                line[(size_t) p] = send[(size_t) i] + low * fb;
                o[(size_t) i] += y * 0.16f;
            }
        }
        for (int base : alls)
        {
            const int d = std::max (1, (int) ((base + spread) * sr / 44100.0));
            Vec line ((size_t) d, 0.0f);
            for (int i = 0, p = 0; i < total; ++i, p = (p + 1) % d)
            {
                const float y = line[(size_t) p];
                line[(size_t) p] = o[(size_t) i] + y * 0.5f;
                o[(size_t) i] = y - o[(size_t) i];
            }
        }
        // Fade the very end of the tail so it never stops abruptly.
        const int f = std::min (tail, total / 4);
        for (int i = 0; i < f; ++i) o[(size_t) (total - 1 - i)] *= (float) i / (float) f;
    }
    return out;
}

void addDelayed (Vec& dst, const Vec& src, int delay, float gain)
{
    for (size_t i = (size_t) std::max (0, delay); i < dst.size(); ++i) dst[i] += gain * src[i - (size_t) delay];
}

// Reverb of one channel; the two channels get decorrelated tails.
Vec room (const Ctx& c, const Vec& v, int tail, double decay, float damp, double lowCut)
{
    auto wet = reverb (Stereo { v, v }, tail, c.sr, decay, damp, lowCut);
    return std::move (wet[(size_t) c.channel]);
}

double rmsOf (const Vec& v)
{
    double e = 0;
    for (float x : v) e += (double) x * x;
    return std::sqrt (e / std::max<size_t> (1, v.size()));
}

// Brings an effect back to the loudness of the material it replaces.
void matchLevel (Vec& v, const Vec& reference, double boost = 1.0)
{
    const double out = rmsOf (v);
    if (out < 1.0e-6) return;
    const float g = (float) std::clamp (rmsOf (reference) * boost / out, 0.2, 4.0);
    for (auto& x : v) x *= g;
}

// Level follower used to make added noise breathe with the voice.
Vec follow (const Vec& v, double sr)
{
    const float att = (float) std::exp (-1.0 / (0.003 * sr)), rel = (float) std::exp (-1.0 / (0.050 * sr));
    Vec e (v.size());
    float env = 0;
    for (size_t i = 0; i < v.size(); ++i)
    {
        const float x = std::abs (v[i]);
        env = x + (x > env ? att : rel) * (env - x);
        e[i] = env;
    }
    return e;
}

float noise (long long i, int channel) { return (float) (hash01 (i * 2 + channel + 17) * 2.0 - 1.0); }

Vec throat (const Ctx& c, const Params& p)
{
    const double formant = p[0] * c.depth;
    const float res = p[1] * c.depth, growl = p[2] * c.depth, breath = p[3] * c.depth;
    const Vec dry = slice (c.in, c.start, c.len);
    Vec out = shifted (c, 0, formant);
    if (res > 0)
    {
        // Two cavities (chest and throat) that move with the formant shift.
        filter (out, Biquad::Peak, c.sr, 280.0 * ratio (formant * 0.5), 1.4, res * 5.0);
        filter (out, Biquad::Peak, c.sr, 900.0 * ratio (formant), 2.8, res * 8.0);
        filter (out, Biquad::Peak, c.sr, 2700.0 * ratio (formant), 3.5, res * 5.0);
    }
    if (growl > 0)
    {
        // Rough false-fold texture: an octave-down layer plus irregular modulation.
        const Vec low = shifted (c, -12, formant - 1.0);
        for (int i = 0; i < c.len; ++i)
        {
            const double t = i / c.sr;
            const double m = std::sin (2 * kPi * 63.0 * t + 2.0 * std::sin (2 * kPi * 13.0 * t));
            out[(size_t) i] = (float) (out[(size_t) i] * (1.0 - growl * 0.35 * (0.5 + 0.5 * m))) + growl * 0.55f * low[(size_t) i];
        }
        saturate (out, growl * 0.6f);
    }
    if (breath > 0)
    {
        Vec air ((size_t) c.len);
        const Vec env = follow (dry, c.sr);
        for (int i = 0; i < c.len; ++i) air[(size_t) i] = noise (i, 0) * env[(size_t) i];
        filter (air, Biquad::HighPass, c.sr, 2200.0 * ratio (formant * 0.5), 0.707);
        filter (air, Biquad::LowPass, c.sr, 9000, 0.707);
        addDelayed (out, air, 0, breath * 0.9f);
    }
    matchLevel (out, dry);
    return out;
}

Vec reverse (const Ctx& c, const Params& p)
{
    const int slices = std::clamp ((int) std::lround (p[0]), 1, 16);
    const float swell = p[3] * c.depth;
    const Vec dry = slice (c.in, c.start, c.len);
    Vec out (dry.size());
    for (int s = 0; s < slices; ++s)
    {
        const int a = (int) ((long long) c.len * s / slices), b = (int) ((long long) c.len * (s + 1) / slices);
        const int n = b - a;
        const int fin  = std::min (n / 2, std::max (1, (int) (p[1] * 0.001 * c.sr)));
        const int fout = std::min (n / 2, std::max (1, (int) (p[2] * 0.001 * c.sr)));
        Vec piece (dry.begin() + a, dry.begin() + b);
        // Reverse reverb: the reverb of the forward audio, played backwards, swells into each word.
        Vec wash = swell > 0 ? room (c, piece, 0, 1.8, 0.35f, 250) : Vec();
        for (int i = 0; i < n; ++i)
        {
            float v = piece[(size_t) (n - 1 - i)];
            if (swell > 0) v = v * (1.0f - 0.35f * swell) + 1.3f * swell * wash[(size_t) (n - 1 - i)];
            out[(size_t) (a + i)] = v * edgeGain (i, n, fin, fout);
        }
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
    const float wow = p[1] * c.depth, flutter = p[2] * c.depth, stop = p[4] * c.depth, hiss = p[5] * c.depth;
    const Vec dry = slice (c.in, c.start, c.len);
    Vec src = std::abs (p[3] * c.depth) > 0.01f ? shifted (c, p[3] * c.depth, p[3] * c.depth) : dry;
    Vec out (src.size());
    const int stopLen = (int) (stop * c.len);
    const int stopStart = c.len - stopLen;
    for (int i = 0; i < c.len; ++i)
    {
        const double t = i / c.sr;
        double pos = i;
        if (i > stopStart && stopLen > 0)
        {
            const double x = (double) (i - stopStart);
            pos = stopStart + x - 0.5 * x * x / stopLen;
        }
        // Wow is a slow drift, flutter a fast irregular shake.
        pos += wow * c.sr * (0.0036 * std::sin (2 * kPi * 0.8 * t) + 0.0012 * std::sin (2 * kPi * 2.3 * t + 1.1))
             + flutter * c.sr * (0.00042 * std::sin (2 * kPi * 9.3 * t + 0.7 * c.channel) + 0.00012 * std::sin (2 * kPi * 23.0 * t));
        float v = lerpAt (src, pos);
        if (i > stopStart && stopLen > 0)
            v *= (float) std::min (1.0, 4.0 * (c.len - i) / (double) stopLen);
        out[(size_t) i] = v;
    }
    const float sat = p[0] * c.depth;
    if (sat > 0)
    {
        // Slightly asymmetric curve for even harmonics.
        const float drive = 1.0f + sat * 6.0f, bias = 0.18f;
        const float makeup = 0.45f / (std::tanh (0.45f * drive + bias) - std::tanh (bias));
        for (auto& x : out) x = (1 - sat) * x + sat * (std::tanh (x * drive + bias) - std::tanh (bias)) * makeup;
        filter (out, Biquad::HighPass, c.sr, 30, 0.707);
        filter (out, Biquad::Peak, c.sr, 95, 0.9, 3.5 * sat);   // head bump
        filter (out, Biquad::Peak, c.sr, 4500, 0.7, -2.0 * sat);
    }
    filter (out, Biquad::LowPass, c.sr, 17000.0 - 9000.0 * sat, 0.707);
    matchLevel (out, dry);
    if (hiss > 0)
    {
        Vec n ((size_t) c.len);
        for (int i = 0; i < c.len; ++i)
        {
            n[(size_t) i] = noise (i, c.channel) * 0.011f;
            const double r = hash01 (i + 991 * c.channel);
            if (r > 0.99993) n[(size_t) i] += noise (i + 5, c.channel) * 0.16f; // crackle
        }
        filter (n, Biquad::HighPass, c.sr, 700, 0.707);
        filter (n, Biquad::LowPass, c.sr, 9000, 0.707);
        addDelayed (out, n, 0, hiss);
    }
    return out;
}

Vec doubler (const Ctx& c, const Params& p)
{
    const Vec dry = slice (c.in, c.start, c.len);
    const double cents = p[1] / 100.0 * c.depth;
    const float width = p[2];
    const double base = p[0] * 0.001 * c.sr;
    const bool left = c.channel == 0;
    // Four takes: detune, timing and drift differ so none of them sound like a copy.
    struct Take { double st, formant, delay, drift, rate, pan; };
    const Take takes[] = { { cents, 0.15, 1.0, 0.0016, 0.55, -1 }, { -cents, -0.15, 1.35, 0.0019, 0.43, 1 },
                           { cents * 0.6, -0.3, 1.8, 0.0022, 0.31, -0.5 }, { -cents * 0.7, 0.3, 2.2, 0.0014, 0.71, 0.5 } };
    Vec sum ((size_t) c.len, 0.0f);
    int index = 0;
    for (const auto& t : takes)
    {
        const Vec v = shifted (c, t.st, t.formant * c.depth);
        const float g = (float) (0.5 * (1.0 + (left ? -t.pan : t.pan) * width)) * (index < 2 ? 1.0f : 0.6f);
        for (int i = 0; i < c.len; ++i)
        {
            const double d = base * t.delay + c.sr * t.drift * std::sin (2 * kPi * t.rate * i / c.sr + index * 1.7);
            if (i - d >= 0) sum[(size_t) i] += g * lerpAt (v, i - d);
        }
        ++index;
    }
    filter (sum, Biquad::HighPass, c.sr, 160, 0.707);
    filter (sum, Biquad::HighShelf, c.sr, 8000, 0.707, 2.0);
    Vec out (dry.size());
    for (int i = 0; i < c.len; ++i) out[(size_t) i] = 0.75f * (dry[(size_t) i] + c.depth * 0.75f * sum[(size_t) i]);
    return out;
}

Vec phone (const Ctx& c, const Params& p)
{
    const Vec dry = slice (c.in, c.start, c.len);
    Vec out = dry;
    filter (out, Biquad::HighPass, c.sr, p[0], 0.541); filter (out, Biquad::HighPass, c.sr, p[0], 1.307);
    filter (out, Biquad::Peak, c.sr, 1100, 1.6, 3.0);
    filter (out, Biquad::Peak, c.sr, 2300, 2.2, 6.0);   // earpiece resonance
    // Line compression: quiet syllables come forward.
    const Vec env = follow (out, c.sr);
    for (size_t i = 0; i < out.size(); ++i)
        out[i] *= (float) std::pow (std::max (0.02f, env[i]) / 0.25f, -0.35f * c.depth);
    const float drive = p[2] * c.depth;
    saturate (out, drive);
    if (drive > 0)
    {
        const float steps = 512.0f - 480.0f * drive; // coarse codec-like quantisation
        for (auto& x : out) x += drive * 0.6f * (std::round (x * steps) / steps - x);
    }
    filter (out, Biquad::LowPass, c.sr, p[1], 0.541); filter (out, Biquad::LowPass, c.sr, p[1], 1.307);
    matchLevel (out, dry);
    const float hiss = p[3] * c.depth;
    if (hiss > 0)
    {
        Vec n ((size_t) c.len);
        for (int i = 0; i < c.len; ++i)
            n[(size_t) i] = noise (i, 0) * 0.045f + (float) (0.008 * std::sin (2 * kPi * 50.0 * i / c.sr));
        filter (n, Biquad::HighPass, c.sr, p[0], 0.707);
        filter (n, Biquad::LowPass, c.sr, p[1], 0.707);
        addDelayed (out, n, 0, hiss);
    }
    return out;
}

Vec rise (const Ctx& c, const Params& p)
{
    const double target = p[0] * c.depth, curve = p[2];
    const float space = p[3] * c.depth;
    const int len = c.len;
    auto shape = [len, curve] (double t) { return std::pow (std::clamp (t / std::max (1, len - 1), 0.0, 1.0), curve); };
    VocoderSettings s;
    s.cancel = c.cancel;
    s.readPos      = [start = c.start] (double t) { return start + t; };
    s.pitchRatio   = [=] (double t) { return ratio (target * shape (t)); };
    s.formantRatio = [] (double) { return 1.0; };
    Vec out = vocode (c.in, c.len, c.sr, s);
    if (space > 0)
    {
        // Reverb and an octave layer build up towards the peak.
        const Vec wash = room (c, out, 0, 2.2, 0.3f, 400);
        for (int i = 0; i < len; ++i)
        {
            const float k = (float) shape (i);
            out[(size_t) i] += space * 0.9f * k * wash[(size_t) i];
        }
    }
    // High-pass that opens the tension like a DJ filter.
    Biquad hp;
    for (int i = 0; i < len; ++i)
    {
        if ((i & 31) == 0) hp.set (Biquad::HighPass, c.sr, 30.0 + 450.0 * space * shape (i), 0.9);
        out[(size_t) i] = hp.tick (out[(size_t) i]);
    }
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
    const int pattern = std::clamp ((int) std::lround (p[3]), 0, kNumPatterns - 1);
    static constexpr const char* masks[kNumPatterns] = { "1111111111111111", "1101101110110110", "0101010101010101", "1011101110111011" };
    const float pong = p[4] * c.depth;
    for (int i = 0; i < c.len; ++i)
    {
        const int k = i / step, j = i % step;
        float g = (masks[pattern][k % 16] == '1' && j < on) ? edgeGain (j, on, fade, fade) : 0.0f;
        if (k % 2 != c.channel) g *= 1.0f - pong; // alternate slices between left and right
        out[(size_t) i] *= 1.0f - c.depth * (1.0f - g);
    }
    return out;
}

Vec freeze (const Ctx& c, const Params& p)
{
    const Vec dry = slice (c.in, c.start, c.len);
    const double at = p[0] * std::max (0, c.len - 1);
    const double span = p[1] * 0.001 * c.sr;
    const double movement = p[2];
    const float space = p[3] * c.depth;
    const int hop = (c.sr > 60000 ? 4096 : 2048) / 4;

    VocoderSettings s;
    s.cancel = c.cancel;
    s.readPos = [=, start = c.start, ch = c.channel] (double t)
    {
        const double drift = 0.5 + 0.5 * std::sin (2 * kPi * t / std::max (1.0, span * 3.0) + ch * 1.9);
        const double jitter = hash01 ((long long) (t / hop) * 2 + ch) - 0.5;
        return start + at + span * movement * (drift + 0.3 * jitter);
    };
    s.pitchRatio = [] (double) { return 1.0; };
    s.formantRatio = [] (double) { return 1.0; };
    Vec frozen = vocode (c.in, c.len, c.sr, s);
    if (space > 0)
    {
        const Vec wash = room (c, frozen, 0, 3.0, 0.3f, 250);
        for (int i = 0; i < c.len; ++i)
            frozen[(size_t) i] = frozen[(size_t) i] * (1.0f - 0.4f * space) + 1.4f * space * wash[(size_t) i];
    }

    if (rmsOf (dry) > 1.0e-4)
        matchLevel (frozen, dry);
    const int xf = std::max (1, (int) (0.040 * c.sr));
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
    const double width = p[5] * c.depth, side = c.channel == 0 ? -1.0 : 1.0;
    VocoderSettings s;
    s.cancel = c.cancel;
    s.readPos = [start = c.start, len = c.len, speed] (double t)
    {
        return start + std::fmod (t * speed, (double) std::max (1, len)); // loops when faster than 1x
    };
    // Left and right wobble in opposite directions for a wide, liquid image.
    s.pitchRatio = [=, sr = c.sr] (double t)
    {
        const double phase = 2 * kPi * rate * t / sr + (side > 0 ? kPi * width : 0.0);
        return ratio (pitch + wobble * 3.0 * std::sin (phase) + side * width * 0.12);
    };
    s.formantRatio = [r = ratio (formant)] (double) { return r; };
    Vec out = vocode (c.in, c.len, c.sr, s);
    if (width > 0) // sweeping resonance, moving opposite in the two channels
    {
        Biquad sweep;
        for (int i = 0; i < c.len; ++i)
        {
            if ((i & 63) == 0)
                sweep.set (Biquad::Peak, c.sr, 1500.0 * std::pow (2.0, side * 1.2 * std::sin (2 * kPi * rate * 0.5 * i / c.sr)), 1.2, 5.0 * width);
            out[(size_t) i] = sweep.tick (out[(size_t) i]) * (float) (1.0 - 0.15 * width);
        }
    }
    return out;
}

//============================================================================== layered voices
double loudness (const Vec& a, const Vec& b)
{
    double e = 0;
    for (size_t i = 0; i < a.size(); ++i) e += (double) a[i] * a[i] + (double) b[i] * b[i];
    return std::sqrt (e / std::max<size_t> (1, 2 * a.size()));
}

// Stereo-linked peak compressor to keep the layers dense and even.
void compress (Stereo& s, double sr, float threshold, float ratioValue)
{
    const float att = (float) std::exp (-1.0 / (0.004 * sr)), rel = (float) std::exp (-1.0 / (0.090 * sr));
    float env = 0;
    for (size_t i = 0; i < s[0].size(); ++i)
    {
        const float x = std::max (std::abs (s[0][i]), std::abs (s[1][i]));
        env = x + (x > env ? att : rel) * (env - x);
        if (env > threshold)
        {
            const float g = std::pow (env / threshold, 1.0f / ratioValue - 1.0f);
            s[0][i] *= g; s[1][i] *= g;
        }
    }
}

struct Layered {
    Stereo direct; // replaces the painted audio
    Stereo space;  // reverb, added on top; longer than direct by the tail
};

Layered demon (const Ctx& l, const Ctx& r, const Params& p)
{
    const float d = l.depth, sat = p[2] * d, subAmt = p[3] * d, width = p[4] * d;
    const double pitch = p[0] * d, formant = p[1] * d, sr = l.sr;
    const bool mono = l.len > 0 && std::equal (l.in.begin() + l.start, l.in.begin() + l.start + l.len, r.in.begin() + r.start);

    Stereo out;
    for (int ch = 0; ch < 2; ++ch)
    {
        const Ctx& c = ch == 0 ? l : r;
        if (ch == 1 && mono) { out[1] = out[0]; break; }
        out[(size_t) ch] = shifted (c, pitch, formant);
        if (subAmt > 0)
        {
            Vec low = shifted (c, pitch - 12.0, formant - 2.0); // an octave under the lead
            filter (low, Biquad::LowPass, sr, 1400, 0.707);
            addDelayed (out[(size_t) ch], low, 0, subAmt * 0.9f);
        }
    }
    if (width > 0) // two detuned "other throats", one per side
    {
        const Vec a = shifted (l, pitch - 0.22 * d, formant - 1.5 * d);
        const Vec b = shifted (r, pitch + 0.19 * d, formant + 1.0 * d);
        addDelayed (out[0], a, (int) (0.014 * sr), width * 0.75f);
        addDelayed (out[1], b, (int) (0.023 * sr), width * 0.75f);
    }
    for (auto& v : out)
    {
        if (sat > 0) // parallel distortion on the mids keeps words intelligible
        {
            Vec dirt = v;
            filter (dirt, Biquad::HighPass, sr, 220, 0.707);
            for (auto& x : dirt) x = 0.22f * std::tanh (x * (6.0f + 24.0f * sat)) + 0.04f * std::tanh (x * x * 40.0f);
            filter (dirt, Biquad::HighPass, sr, 120, 0.707);
            filter (dirt, Biquad::LowPass, sr, 5200, 0.707);
            addDelayed (v, dirt, 0, sat * 0.7f);
        }
        filter (v, Biquad::HighPass, sr, 40, 0.707);
        filter (v, Biquad::Peak, sr, 130, 0.9, 4.0 * d);
        filter (v, Biquad::Peak, sr, 420, 1.0, -3.0 * d);
        filter (v, Biquad::Peak, sr, 2600, 0.9, 3.5 * d);
        filter (v, Biquad::LowPass, sr, 16000.0 - 7000.0 * d, 0.707);
    }
    compress (out, sr, 0.18f, 3.5f);
    return { std::move (out), {} };
}

Layered angel (const Ctx& l, const Ctx& r, const Params& p)
{
    const float d = l.depth, sat = p[2] * d, choir = p[3] * d, shimmer = p[4] * d;
    const double pitch = p[0] * d, formant = p[1] * d, sr = l.sr;

    Stereo out;
    for (int ch = 0; ch < 2; ++ch)
    {
        const Ctx& c = ch == 0 ? l : r;
        const double side = ch == 0 ? -1.0 : 1.0;
        auto& v = out[(size_t) ch];
        v = shifted (c, pitch, formant);
        for (auto& x : v) x *= 0.8f;
        if (choir > 0)
        {
            // Detuned singers around the original note and the lead, different on each side.
            const Vec low  = shifted (c, side * 0.11, formant * 0.5);
            const Vec high = shifted (c, pitch - side * 0.14, formant + 1.0);
            addDelayed (v, low,  (int) ((ch == 0 ? 0.017 : 0.026) * sr), choir * 0.85f);
            addDelayed (v, high, (int) ((ch == 0 ? 0.031 : 0.021) * sr), choir * 0.55f);
        }
        if (shimmer > 0)
        {
            Vec air = shifted (c, pitch + 12.0, formant + 2.0);
            filter (air, Biquad::HighPass, sr, 2500, 0.707);
            addDelayed (v, air, (int) (0.012 * sr), shimmer * 0.6f);
        }
        saturate (v, sat);
        filter (v, Biquad::HighPass, sr, 180, 0.707);
        filter (v, Biquad::Peak, sr, 3200, 1.0, -2.5 * d);
        filter (v, Biquad::HighShelf, sr, 7500, 0.707, 6.0 * d);
    }
    compress (out, sr, 0.2f, 2.5f);
    return { std::move (out), {} };
}

// Loudness-matches the layers to the painted original and builds the reverb.
void finishVoice (Layered& v, const Ctx& l, const Ctx& r, bool isAngel, float space, int tail)
{
    const double in  = loudness (slice (l.in, l.start, l.len), slice (r.in, r.start, r.len));
    const double out = loudness (v.direct[0], v.direct[1]);
    const float gain = out > 1.0e-6 ? (float) std::clamp (in * (isAngel ? 1.0 : 1.15) / out, 0.1, 6.0) : 1.0f;
    for (auto& c : v.direct) for (auto& x : c) x *= gain;

    if (space <= 0) { v.space = {}; return; }
    Stereo send = v.direct;
    const int fade = std::min (l.len / 2, (int) (0.012 * l.sr) + 1);
    for (auto& c : send) for (int i = 0; i < l.len; ++i) c[(size_t) i] *= edgeGain (i, l.len, fade, fade);
    v.space = isAngel ? reverb (send, tail, l.sr, 2.8, 0.25f, 350)
                      : reverb (send, tail, l.sr, 1.3, 0.65f, 180);
    const float wet = space * (isAngel ? 0.75f : 0.5f);
    for (auto& c : v.space) for (auto& x : c) x *= wet;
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
        case FxType::Demon:
        case FxType::Angel:   break; // stereo, handled by demon() / angel()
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
        const bool mono = out.ch[0] == out.ch[1]
                          && (r.type == FxType::Throat || r.type == FxType::Stutter || r.type == FxType::Phone);

        std::array<Vec, 2> wet, space;
        const bool layered = r.type == FxType::Demon || r.type == FxType::Angel;
        if (layered)
        {
            const bool isAngel = r.type == FxType::Angel;
            const int tail = std::min (total - end, (int) ((isAngel ? 2.2 : 1.0) * original.sampleRate));
            const Ctx left  { out.ch[0], start, len, 0, original.sampleRate, g.bpm, g.intensity, cancel };
            const Ctx right { out.ch[1], start, len, 1, original.sampleRate, g.bpm, g.intensity, cancel };
            auto v = isAngel ? angel (left, right, r.params) : demon (left, right, r.params);
            if (cancel != nullptr && cancel->load()) return false;
            finishVoice (v, left, right, isAngel, r.params[5] * g.intensity, tail);
            wet = std::move (v.direct);
            space = std::move (v.space);
        }
        for (int ch = 0; ch < 2 && ! layered; ++ch)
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

        for (int ch = 0; ch < 2; ++ch)
        {
            const int n = std::min ((int) space[(size_t) ch].size(), total - start);
            for (int i = 0; i < n; ++i)
            {
                out.ch[(size_t) ch][(size_t) (start + i)] += blend * space[(size_t) ch][(size_t) i];
                touched[(size_t) (start + i)] = 1;
            }
        }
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
