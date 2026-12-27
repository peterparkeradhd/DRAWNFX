#pragma once
#include "Processor.h"

namespace presets {

struct Factory { const char* name; std::function<void (Settings&, float& mix)> apply; };

inline const std::vector<Factory>& factory()
{
    using dfx::FxType;
    static const auto set = [] (Settings& s, FxType t, std::initializer_list<float> v)
    {
        size_t i = 0;
        for (float x : v) s.fx[(size_t) t][i++] = x;
    };
    static const std::vector<Factory> list {
        { "Init", [] (Settings&, float&) {} },
        { "Dark Verse", [] (Settings& s, float&) {
              set (s, FxType::Demon,  { -12, -5, 0.65f, 0.35f, 0.7f, 0.35f, 1 });
              set (s, FxType::Throat, { -6, 0.6f, 0.3f, 0.2f, 1 });
              set (s, FxType::Double, { 28, 18, 1, 0.7f }); } },
        { "Angel Hook", [] (Settings& s, float&) {
              set (s, FxType::Angel,  { 12, 3, 0.05f, 0.8f, 0.5f, 0.7f, 0.85f });
              set (s, FxType::Double, { 18, 9, 1, 0.9f });
              set (s, FxType::Rise,   { 7, -9, 1.4f, 0.6f, 1 }); } },
        { "Radio Intro", [] (Settings& s, float&) {
              set (s, FxType::Phone, { 650, 2800, 0.6f, 0.3f, 1 });
              set (s, FxType::Tape,  { 0.7f, 0.25f, 0.3f, 0, 0, 0.45f, 1 }); } },
        { "Glitch Pop", [] (Settings& s, float&) {
              set (s, FxType::Stutter, { 5, 0.05f, 1, 1 });
              set (s, FxType::Chop,    { 5, 0.45f, 2, 1, 0.7f, 1 });
              set (s, FxType::Reverse, { 4, 4, 4, 0.2f, 1 });
              set (s, FxType::Warp,    { 1.6f, 0, 0.6f, 7, 3, 0.8f, 1 }); } },
        { "Slowed Tape", [] (Settings& s, float&) {
              set (s, FxType::Tape, { 0.55f, 0.6f, 0.25f, -3, 0.35f, 0.3f, 1 });
              set (s, FxType::Warp, { 0.5f, -3, 0.15f, 1.2f, -2, 0.6f, 1 }); } },
    };
    return list;
}

inline juce::File userFolder()
{
    return juce::File::getSpecialLocation (juce::File::userApplicationDataDirectory).getChildFile ("DRAWNFX").getChildFile ("Presets");
}

inline std::unique_ptr<juce::XmlElement> toXml (const Settings& s, float mix)
{
    auto x = std::make_unique<juce::XmlElement> ("DrawnFxPreset");
    x->setAttribute ("intensity", s.intensity);
    x->setAttribute ("amount", s.amount);
    x->setAttribute ("fade", s.fadeMs);
    x->setAttribute ("mix", mix);
    for (int t = 0; t < dfx::kNumEffects; ++t)
    {
        const auto& spec = dfx::fxSpec ((dfx::FxType) t);
        auto* fx = x->createNewChildElement (spec.name);
        for (int p = 0; p < spec.numParams; ++p)
            fx->setAttribute (juce::String (spec.params[(size_t) p].name).removeCharacters (" "), (double) s.fx[(size_t) t][(size_t) p]);
    }
    return x;
}

inline bool fromXml (const juce::XmlElement& x, Settings& s, float& mix)
{
    if (! x.hasTagName ("DrawnFxPreset")) return false;
    auto get = [] (const juce::XmlElement& e, const juce::String& n, float def, float lo, float hi)
    {
        const float v = (float) e.getDoubleAttribute (n, def);
        return std::isfinite (v) ? juce::jlimit (lo, hi, v) : def;
    };
    s.intensity = get (x, "intensity", 1, 0, 1);
    s.amount    = get (x, "amount", 1, 0, 1);
    s.fadeMs    = get (x, "fade", 12, 2, 250);
    mix         = get (x, "mix", 1, 0, 1);
    for (int t = 0; t < dfx::kNumEffects; ++t)
    {
        const auto& spec = dfx::fxSpec ((dfx::FxType) t);
        if (const auto* fx = x.getChildByName (spec.name))
            for (int p = 0; p < spec.numParams; ++p)
            {
                const auto& ps = spec.params[(size_t) p];
                s.fx[(size_t) t][(size_t) p] = get (*fx, juce::String (ps.name).removeCharacters (" "), ps.def, ps.min, ps.max);
            }
    }
    return true;
}

// Loads values into the settings and updates already painted regions (undoable).
inline void apply (DrawnFxProcessor& proc, const std::function<void (Settings&, float&)>& fn)
{
    float mix = 1.0f;
    proc.undoPoint();
    proc.edit ([&] (dfx::Document& d, Settings& s)
    {
        const Settings keep = s;
        s = Settings();
        s.snap = keep.snap; s.grid = keep.grid; s.brushPx = keep.brushPx;
        fn (s, mix);
        for (const auto& r : d.regions())
            if (auto* m = d.find (r.id)) { m->params = s.fx[(size_t) m->type]; m->fadeMs = s.fadeMs; m->amount = s.amount; }
    });
    *proc.mixParam = mix;
}

} // namespace presets
