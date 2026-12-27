#pragma once
#include "Processor.h"
#include "LookAndFeel.h"

enum class Tool { Paint, Select, Erase };

class WaveformView : public juce::Component, private juce::ScrollBar::Listener
{
public:
    explicit WaveformView (DrawnFxProcessor&);

    Tool tool = Tool::Paint;
    dfx::FxType effect = dfx::FxType::Throat;
    int selectedId = 0;
    std::function<void()> onSelectionChanged;

    void refresh();                  // call when take, regions or render result changed
    void zoom (double factor, float anchorX = -1);
    void fit();
    void deleteSelected();
    void tick();                     // ~60 Hz: eased zoom and playhead updates

    void paint (juce::Graphics&) override;
    void resized() override;
    void mouseDown (const juce::MouseEvent&) override;
    void mouseDrag (const juce::MouseEvent&) override;
    void mouseUp (const juce::MouseEvent&) override;
    void mouseMove (const juce::MouseEvent&) override;
    void mouseExit (const juce::MouseEvent&) override;
    void mouseDoubleClick (const juce::MouseEvent&) override;
    void mouseWheelMove (const juce::MouseEvent&, const juce::MouseWheelDetails&) override;

private:
    enum class Drag { None, Paint, Erase, Move, TrimStart, TrimEnd, Seek };
    static constexpr int kRuler = 24, kBar = 10, kBlock = 128;

    struct Peaks {
        std::shared_ptr<const dfx::Audio> source;
        std::vector<std::pair<float, float>> blocks;
        void build (std::shared_ptr<const dfx::Audio>);
        std::pair<float, float> range (juce::int64 a, juce::int64 b) const;
    };

    int length() const { return take.audio != nullptr ? take.audio->size() : 0; }
    double xToSample (float x) const { return viewStart + x * samplesPerPixel; }
    float sampleToX (double s) const { return (float) ((s - viewStart) / samplesPerPixel); }
    double gridSamples() const;
    double snapped (double sample, int direction) const; // -1 floor, 0 nearest, 1 ceil
    std::pair<juce::int64, juce::int64> brushRange() const;
    int regionAt (juce::Point<float>) const;
    int laneOf (size_t index) const;
    juce::Rectangle<float> waveArea() const;
    void clampView();
    void paintRegion (juce::int64 start, juce::int64 end);
    void select (int id);
    void scrollBarMoved (juce::ScrollBar*, double) override;

    DrawnFxProcessor& proc;
    Take take;
    std::vector<dfx::Region> regions;
    Peaks dry, wet;
    juce::ScrollBar scroll { false };
    double samplesPerPixel = 100, viewStart = 0;
    double targetSpp = 0, anchorSample = 0;
    float anchorPixel = 0, lastPlayheadX = -10;
    Drag drag = Drag::None;
    float dragMinX = 0, dragMaxX = 0, hoverX = -1000;
    double dragOrigin = 0;
    juce::int64 origStart = 0, origEnd = 0;
    bool editStarted = false, lastWasClickPaint = false;
};
