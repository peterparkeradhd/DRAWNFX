#pragma once
// Data model: effect types, parameter specs, painted regions and undo history.
// Pure C++17, no JUCE dependency.
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <vector>

namespace dfx {

constexpr int kNumEffects = 12;
constexpr int kMaxParams  = 7;

enum class FxType : int { Throat, Reverse, Stutter, Tape, Demon, Angel, Double, Phone, Rise, Chop, Freeze, Warp };

struct ParamSpec {
    const char* name;
    float min, max, def;
    float skewMid;      // <= min means linear
    float step;         // 0 = continuous
    const char* suffix; // "note" = index into kNoteNames
};

struct FxSpec {
    const char* name;
    std::uint32_t colour;
    int numParams;
    std::array<ParamSpec, kMaxParams> params;
};

inline constexpr const char* kNoteNames[] = { "1/4", "1/8", "1/8T", "1/16", "1/16T", "1/32", "1/64" };
inline constexpr double kNoteBeats[]      = { 1.0,   0.5,   1.0/3,  0.25,   1.0/6,   0.125,  0.0625 };
constexpr int kNumNotes = 7;
inline constexpr const char* kPatternNames[] = { "Straight", "Trance", "Offbeat", "Gallop" };
constexpr int kNumPatterns = 4;

inline const FxSpec& fxSpec (FxType t)
{
    static const std::array<FxSpec, kNumEffects> specs {{
        { "THROAT", 0xffb46cff, 5, {{ { "Formant", -12, 12, -4, -100, 0, " st" }, { "Resonance", 0, 1, 0.4f, -1, 0, "%" }, { "Growl", 0, 1, 0, -1, 0, "%" }, { "Breath", 0, 1, 0.15f, -1, 0, "%" }, { "Mix", 0, 1, 1, -1, 0, "%" } }} },
        { "REVERSE", 0xff3d8bff, 5, {{ { "Slices", 1, 16, 1, -1, 1, "" }, { "Fade In", 1, 200, 8, 30, 0, " ms" }, { "Fade Out", 1, 200, 8, 30, 0, " ms" }, { "Swell", 0, 1, 0.35f, -1, 0, "%" }, { "Mix", 0, 1, 1, -1, 0, "%" } }} },
        { "STUTTER", 0xff39ff88, 4, {{ { "Rate", 0, 6, 3, -1, 1, "note" }, { "Decay", 0, 1, 0.15f, -1, 0, "%" }, { "Pitch", -12, 12, 0, -100, 1, " st" }, { "Mix", 0, 1, 1, -1, 0, "%" } }} },
        { "TAPE", 0xffffa23d, 7, {{ { "Saturation", 0, 1, 0.45f, -1, 0, "%" }, { "Wow", 0, 1, 0.3f, -1, 0, "%" }, { "Flutter", 0, 1, 0.2f, -1, 0, "%" }, { "Pitch", -12, 12, 0, -100, 0, " st" }, { "Tape Stop", 0, 1, 0, -1, 0, "%" }, { "Noise", 0, 1, 0.15f, -1, 0, "%" }, { "Mix", 0, 1, 1, -1, 0, "%" } }} },
        { "DEMON", 0xffff3d5e, 7, {{ { "Pitch", -24, 0, -5, -100, 0, " st" }, { "Formant", -12, 0, -4, -100, 0, " st" }, { "Saturation", 0, 1, 0.5f, -1, 0, "%" }, { "Sub", 0, 1, 0.5f, -1, 0, "%" }, { "Width", 0, 1, 0.6f, -1, 0, "%" }, { "Space", 0, 1, 0.25f, -1, 0, "%" }, { "Mix", 0, 1, 1, -1, 0, "%" } }} },
        { "ANGEL", 0xff7ff6ff, 7, {{ { "Pitch", 0, 24, 12, -100, 0, " st" }, { "Formant", 0, 12, 2, -100, 0, " st" }, { "Saturation", 0, 1, 0.1f, -1, 0, "%" }, { "Choir", 0, 1, 0.6f, -1, 0, "%" }, { "Shimmer", 0, 1, 0.35f, -1, 0, "%" }, { "Space", 0, 1, 0.5f, -1, 0, "%" }, { "Mix", 0, 1, 1, -1, 0, "%" } }} },
        { "DOUBLE", 0xff5ce1b0, 4, {{ { "Delay", 5, 80, 22, -1, 0, " ms" }, { "Detune", 0, 50, 12, -1, 0, " ct" }, { "Width", 0, 1, 0.8f, -1, 0, "%" }, { "Mix", 0, 1, 0.8f, -1, 0, "%" } }} },
        { "PHONE", 0xffffe14d, 5, {{ { "Low Cut", 80, 1500, 400, 400, 0, " Hz" }, { "High Cut", 1500, 8000, 3200, 3500, 0, " Hz" }, { "Distortion", 0, 1, 0.3f, -1, 0, "%" }, { "Line Noise", 0, 1, 0.1f, -1, 0, "%" }, { "Mix", 0, 1, 1, -1, 0, "%" } }} },
        { "RISE", 0xffff5ce8, 5, {{ { "Pitch", 0, 24, 12, -100, 0, " st" }, { "Start Vol", -36, 0, -12, -100, 0, " dB" }, { "Curve", 0.3f, 4, 1.6f, 1.2f, 0, "" }, { "Space", 0, 1, 0.4f, -1, 0, "%" }, { "Mix", 0, 1, 1, -1, 0, "%" } }} },
        { "CHOP", 0xffa6ff3d, 6, {{ { "Rate", 0, 6, 3, -1, 1, "note" }, { "Gate", 0.05f, 0.95f, 0.5f, -1, 0, "%" }, { "Smooth", 1, 40, 4, 10, 0, " ms" }, { "Pattern", 0, 3, 0, -1, 1, "pattern" }, { "Ping Pong", 0, 1, 0, -1, 0, "%" }, { "Mix", 0, 1, 1, -1, 0, "%" } }} },
        { "FREEZE", 0xff9fc4ff, 5, {{ { "Position", 0, 1, 0.25f, -1, 0, "%" }, { "Window", 20, 400, 100, 120, 0, " ms" }, { "Movement", 0, 1, 0.3f, -1, 0, "%" }, { "Space", 0, 1, 0.35f, -1, 0, "%" }, { "Mix", 0, 1, 1, -1, 0, "%" } }} },
        { "WARP", 0xffff7a5c, 7, {{ { "Speed", 0.25f, 3, 0.6f, 1, 0, "x" }, { "Pitch", -12, 12, 0, -100, 0, " st" }, { "Wobble", 0, 1, 0.35f, -1, 0, "%" }, { "Wobble Rate", 0.2f, 12, 3, 3, 0, " Hz" }, { "Formant", -12, 12, 0, -100, 0, " st" }, { "Width", 0, 1, 0.5f, -1, 0, "%" }, { "Mix", 0, 1, 1, -1, 0, "%" } }} },
    }};
    return specs[(size_t) std::clamp ((int) t, 0, kNumEffects - 1)];
}

using Params = std::array<float, kMaxParams>;

inline Params defaultParams (FxType t)
{
    Params p {};
    const auto& s = fxSpec (t);
    for (int i = 0; i < s.numParams; ++i) p[(size_t) i] = s.params[(size_t) i].def;
    return p;
}

struct Region {
    int id = 0;
    FxType type = FxType::Throat;
    std::int64_t start = 0, end = 0; // samples, [start, end)
    float fadeMs = 12.0f;
    float amount = 1.0f;             // strength of this painted area
    Params params {};
};

// Non-destructive edit list. Order = processing order (later regions stack on earlier ones).
class Document {
public:
    const std::vector<Region>& regions() const { return list; }

    Region* find (int id)
    {
        for (auto& r : list) if (r.id == id) return &r;
        return nullptr;
    }

    // Call once before a user gesture that changes regions.
    void beginEdit()
    {
        undoStack.push_back (list);
        if (undoStack.size() > 200) undoStack.erase (undoStack.begin());
        redoStack.clear();
    }

    // Adds a region, merging with overlapping regions of the same effect and settings.
    int paint (Region r)
    {
        if (r.end <= r.start) return 0;
        for (auto it = list.begin(); it != list.end();)
        {
            if (it->type == r.type && it->params == r.params && std::abs (it->amount - r.amount) < 1.0e-6f
                && it->start <= r.end && r.start <= it->end)
            {
                r.start = std::min (r.start, it->start);
                r.end   = std::max (r.end, it->end);
                it = list.erase (it);
            }
            else ++it;
        }
        r.id = nextId++;
        list.push_back (r);
        return r.id;
    }

    // Removes [start, end) from every region, splitting where necessary.
    void erase (std::int64_t start, std::int64_t end, std::int64_t minLength)
    {
        std::vector<Region> out;
        for (const auto& r : list)
        {
            if (r.end <= start || r.start >= end) { out.push_back (r); continue; }
            if (start - r.start >= minLength) { auto a = r; a.end = start; out.push_back (a); }
            if (r.end - end >= minLength)     { auto b = r; b.start = end; b.id = nextId++; out.push_back (b); }
        }
        list = std::move (out);
    }

    void remove (int id)
    {
        list.erase (std::remove_if (list.begin(), list.end(), [id] (const Region& r) { return r.id == id; }), list.end());
    }

    void clear() { list.clear(); }
    void reset() { list.clear(); undoStack.clear(); redoStack.clear(); }

    void restore (std::vector<Region> regions)
    {
        reset();
        list = std::move (regions);
        for (const auto& r : list) nextId = std::max (nextId, r.id + 1);
    }

    bool canUndo() const { return ! undoStack.empty(); }
    bool canRedo() const { return ! redoStack.empty(); }

    void undo()
    {
        if (undoStack.empty()) return;
        redoStack.push_back (list);
        list = std::move (undoStack.back());
        undoStack.pop_back();
    }

    void redo()
    {
        if (redoStack.empty()) return;
        undoStack.push_back (list);
        list = std::move (redoStack.back());
        redoStack.pop_back();
    }

private:
    std::vector<Region> list;
    std::vector<std::vector<Region>> undoStack, redoStack;
    int nextId = 1;
};

} // namespace dfx
