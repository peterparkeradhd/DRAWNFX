#include "Vocoder.h"
#include <algorithm>
#include <cmath>
#include <complex>

namespace dfx {
namespace {

using cd = std::complex<double>;
constexpr double kPi = 3.14159265358979323846;

// tw holds exp(-2*pi*i*k/n) for k < n/2.
void fft (std::vector<cd>& a, const std::vector<cd>& tw, bool inverse)
{
    const size_t n = a.size();
    for (size_t i = 1, j = 0; i < n; ++i)
    {
        size_t bit = n >> 1;
        for (; j & bit; bit >>= 1) j ^= bit;
        j ^= bit;
        if (i < j) std::swap (a[i], a[j]);
    }
    for (size_t len = 2; len <= n; len <<= 1)
    {
        const size_t stride = n / len;
        for (size_t i = 0; i < n; i += len)
            for (size_t j = 0; j < len / 2; ++j)
            {
                const double wr = tw[j * stride].real(), wi = inverse ? -tw[j * stride].imag() : tw[j * stride].imag();
                const cd x = a[i + j + len / 2];
                const cd v (x.real() * wr - x.imag() * wi, x.real() * wi + x.imag() * wr);
                const cd u = a[i + j];
                a[i + j] = u + v;
                a[i + j + len / 2] = u - v;
            }
    }
    if (inverse) for (auto& x : a) x /= (double) n;
}

double princ (double p) { return p - 2 * kPi * std::floor (p / (2 * kPi) + 0.5); }

// Smooth spectral envelope by low-pass liftering the log magnitude.
void envelope (const std::vector<double>& mag, std::vector<double>& env, std::vector<cd>& work, const std::vector<cd>& tw, int lifter)
{
    const int n = (int) work.size(), half = n / 2;
    for (int k = 0; k <= half; ++k)
    {
        const double l = std::log (mag[(size_t) k] + 1e-7);
        work[(size_t) k] = l;
        if (k > 0 && k < half) work[(size_t) (n - k)] = l;
    }
    fft (work, tw, true);
    for (int i = lifter; i <= n - lifter; ++i) work[(size_t) i] = 0;
    fft (work, tw, false);
    for (int k = 0; k <= half; ++k) env[(size_t) k] = std::exp (work[(size_t) k].real());
}

} // namespace

// Pitch shifting = phase-vocoder time stretch by the pitch ratio, then resampling.
// The spectral envelope is pre-warped so formants end up at formantRatio.
std::vector<float> vocode (const std::vector<float>& input, int outLength, double sampleRate, const VocoderSettings& s)
{
    if (outLength <= 0) return {};
    const int n    = sampleRate > 60000 ? 4096 : 2048;
    const int half = n / 2;
    const int hop  = n / 4;
    const int lifter = std::max (20, (int) (sampleRate * 0.0016));

    std::vector<double> window ((size_t) n);
    std::vector<cd> tw ((size_t) half);
    for (int i = 0; i < n; ++i) window[(size_t) i] = 0.5 - 0.5 * std::cos (2 * kPi * i / n);
    for (int k = 0; k < half; ++k) tw[(size_t) k] = std::polar (1.0, -2 * kPi * k / n);

    // warped[t] = position of output sample t in the stretched signal.
    std::vector<double> warped ((size_t) outLength);
    double acc = 0;
    for (int t = 0; t < outLength; ++t)
    {
        warped[(size_t) t] = acc;
        acc += std::clamp (s.pitchRatio ((double) t), 0.2, 5.0);
    }
    const int stretchedLength = (int) std::ceil (acc) + 4;

    std::vector<double> out ((size_t) stretchedLength, 0.0), norm ((size_t) stretchedLength, 0.0);
    std::vector<cd> cur ((size_t) n), prev ((size_t) n), syn ((size_t) n), work ((size_t) n);
    std::vector<double> mag ((size_t) half + 1), phase ((size_t) half + 1), freq ((size_t) half + 1),
                        env ((size_t) half + 1), synPhase ((size_t) half + 1, 0.0);
    std::vector<int> peaks;
    bool first = true;

    auto sampleAt = [&] (double pos) -> double
    {
        const double fl = std::floor (pos);
        const auto i = (long long) fl;
        const double f = pos - fl;
        const auto get = [&] (long long j) { return (j >= 0 && j < (long long) input.size()) ? (double) input[(size_t) j] : 0.0; };
        if (f < 1e-9) return get (i);
        const double y0 = get (i - 1), y1 = get (i), y2 = get (i + 1), y3 = get (i + 2);
        return y1 + 0.5 * f * (y2 - y0 + f * (2 * y0 - 5 * y1 + 4 * y2 - y3 + f * (3 * (y1 - y2) + y3 - y0)));
    };

    size_t tIndex = 0;
    for (long long centre = -half + hop; centre < stretchedLength + half; centre += hop)
    {
        if (s.cancel != nullptr && s.cancel->load()) break;
        while (tIndex + 1 < warped.size() && warped[tIndex + 1] <= (double) centre) ++tIndex;
        const double t  = (double) tIndex;
        const double pr = std::clamp (s.pitchRatio (t), 0.2, 5.0);
        const double fr = std::clamp (s.formantRatio (t), 0.3, 3.0);
        // Before the start / after the end keep reading at the nominal rate.
        double extra = 0;
        if (centre < 0) extra = (double) centre / pr;
        else if ((double) centre > warped.back()) extra = ((double) centre - warped.back()) / pr;
        else extra = ((double) centre - warped[tIndex]) / pr;
        const double rp = s.readPos (t) + extra;

        for (int i = 0; i < n; ++i)
        {
            cur[(size_t) i]  = sampleAt (rp - half + i) * window[(size_t) i];
            prev[(size_t) i] = sampleAt (rp - half + i - hop) * window[(size_t) i];
        }
        fft (cur, tw, false);
        fft (prev, tw, false);

        for (int k = 0; k <= half; ++k)
        {
            mag[(size_t) k]   = std::abs (cur[(size_t) k]);
            phase[(size_t) k] = std::arg (cur[(size_t) k]);
            const double expected = 2 * kPi * k * hop / n;
            freq[(size_t) k] = (expected + princ (phase[(size_t) k] - std::arg (prev[(size_t) k]) - expected)) / hop;
        }
        envelope (mag, env, work, tw, lifter);

        peaks.clear();
        for (int k = 1; k < half; ++k)
            if (mag[(size_t) k] > mag[(size_t) k - 1] && mag[(size_t) k] >= mag[(size_t) k + 1]
                && (k < 2 || mag[(size_t) k] > mag[(size_t) k - 2]) && (k > half - 2 || mag[(size_t) k] >= mag[(size_t) k + 2]))
                peaks.push_back (k);

        std::fill (syn.begin(), syn.end(), cd (0));
        std::vector<double> newPhase = synPhase;
        const int limit = (int) std::min ((double) half, half / pr); // anti-aliasing for resampling

        for (size_t p = 0; p < peaks.size(); ++p)
        {
            const int pk = peaks[p];
            const int lo = p == 0 ? 0 : (peaks[p - 1] + pk) / 2 + 1;
            const int hi = p + 1 == peaks.size() ? half : (pk + peaks[p + 1]) / 2;
            const double peakPhase = first ? phase[(size_t) pk] : synPhase[(size_t) pk] + freq[(size_t) pk] * hop;
            for (int k = lo; k <= hi; ++k)
            {
                const double ph = peakPhase + (phase[(size_t) k] - phase[(size_t) pk]);
                newPhase[(size_t) k] = ph;
                if (k > limit) continue;
                const double srcBin = std::min ((double) half, k * pr / fr);
                const int a = (int) srcBin, b = std::min (half, a + 1);
                const double e = env[(size_t) a] + (srcBin - a) * (env[(size_t) b] - env[(size_t) a]);
                const double gain = std::min (8.0, e / (env[(size_t) k] + 1e-9));
                syn[(size_t) k] = std::polar (mag[(size_t) k] * gain, ph);
            }
        }
        synPhase = newPhase;
        first = false;

        syn[0] = syn[0].real();
        syn[(size_t) half] = syn[(size_t) half].real();
        for (int k = 1; k < half; ++k) syn[(size_t) (n - k)] = std::conj (syn[(size_t) k]);
        fft (syn, tw, true);

        for (int i = 0; i < n; ++i)
        {
            const long long o = centre - half + i;
            if (o < 0 || o >= stretchedLength) continue;
            out[(size_t) o]  += syn[(size_t) i].real() * window[(size_t) i];
            norm[(size_t) o] += window[(size_t) i] * window[(size_t) i];
        }
    }

    for (int i = 0; i < stretchedLength; ++i)
        out[(size_t) i] /= std::max (norm[(size_t) i], 1e-6);

    std::vector<float> result ((size_t) outLength);
    for (int t = 0; t < outLength; ++t)
    {
        const double u = warped[(size_t) t];
        const auto i = (size_t) u;
        const double f = u - (double) i;
        const double y0 = out[i > 0 ? i - 1 : 0], y1 = out[i], y2 = out[i + 1], y3 = out[i + 2];
        result[(size_t) t] = (float) (y1 + 0.5 * f * (y2 - y0 + f * (2 * y0 - 5 * y1 + 4 * y2 - y3 + f * (3 * (y1 - y2) + y3 - y0))));
    }
    return result;
}

} // namespace dfx
