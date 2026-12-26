#pragma once
// Phase vocoder with identity phase locking, spectral-peak pitch shifting and
// cepstral formant control. Offline only (allocates), used by the render thread.
#include <atomic>
#include <functional>
#include <vector>

namespace dfx {

struct VocoderSettings {
    // All functions take the output position in samples relative to the segment start.
    std::function<double (double)> readPos;    // absolute input position to analyse
    std::function<double (double)> pitchRatio; // 1 = unchanged
    std::function<double (double)> formantRatio;
    const std::atomic<bool>* cancel = nullptr;
};

// Produces outLength samples. Context outside the segment is read from input.
std::vector<float> vocode (const std::vector<float>& input, int outLength, double sampleRate, const VocoderSettings&);

} // namespace dfx
