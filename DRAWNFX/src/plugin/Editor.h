#pragma once
#include "Processor.h"
#include "LookAndFeel.h"
#include "WaveformView.h"

class Knob : public juce::Component
{
public:
    Knob();
    void setup (const juce::String& name, juce::Colour accent);
    void resized() override;
    juce::Slider slider;
    juce::Label label;
};

class DrawnFxEditor : public juce::AudioProcessorEditor,
                      private juce::ChangeListener,
                      private juce::Timer
{
public:
    explicit DrawnFxEditor (DrawnFxProcessor&);
    ~DrawnFxEditor() override;

    void paint (juce::Graphics&) override;
    void resized() override;
    bool keyPressed (const juce::KeyPress&) override;

private:
    void changeListenerCallback (juce::ChangeBroadcaster*) override { sync(); }
    void timerCallback() override;
    void sync();
    void setTool (Tool);
    void chooseEffect (dfx::FxType);
    void buildEffectKnobs();
    void setupGlobalKnobs();
    void refreshPresetList();
    void loadPreset (int index);
    void savePreset();
    void openPreset();
    void button (juce::TextButton&, const juce::String&, juce::Colour, std::function<void()>);

    DrawnFxProcessor& proc;
    DrawnLookAndFeel look;
    WaveformView wave;

    juce::TextButton capture, play, stop, loop, syncHost, paintTool, selectTool, eraseTool, snap,
                     undo, redo, clearFx, deleteTake, zoomOut, zoomIn, zoomFit,
                     ab, prevPreset, nextPreset, savePresetButton, loadPresetButton;
    juce::ComboBox gridBox, presetBox;
    std::array<juce::TextButton, dfx::kNumEffects> fxButtons;
    std::array<Knob, dfx::kMaxParams> fxKnobs;
    Knob intensity, amount, fade, brush, mix;
    std::unique_ptr<juce::SliderParameterAttachment> mixAttachment;
    std::unique_ptr<juce::FileChooser> chooser;
    juce::Array<juce::File> userPresets;
    juce::Rectangle<int> fxPanel, globalPanel;
    std::array<juce::Rectangle<int>, 5> toolGroups;
    float pulse = 0.0f;
    bool wasRendering = false;
    int deleteArmed = 0, builtEffect = -1;
};
