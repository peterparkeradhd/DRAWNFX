#pragma once
#include <juce_audio_formats/juce_audio_formats.h>
#include <juce_audio_processors/juce_audio_processors.h>
#include "../core/Renderer.h"

// The captured vocal plus its position on the host timeline.
struct Take {
    std::shared_ptr<const dfx::Audio> audio;
    juce::int64 hostStart = -1; // host time in samples at the first recorded sample, -1 = unknown
    double ppqStart = 0.0, bpm = 120.0;
    int tsNum = 4, tsDen = 4;
};

// Everything the user can change that is not part of the take.
struct Settings {
    std::array<dfx::Params, dfx::kNumEffects> fx;
    float intensity = 1.0f, amount = 1.0f, fadeMs = 12.0f, brushPx = 28.0f;
    bool snap = false;
    int grid = 3; // index into dfx::kNoteBeats
    Settings() { for (int i = 0; i < dfx::kNumEffects; ++i) fx[(size_t) i] = dfx::defaultParams ((dfx::FxType) i); }
};

class DrawnFxProcessor : public juce::AudioProcessor,
                         public juce::ChangeBroadcaster,
                         private juce::Timer,
                         private juce::Thread
{
public:
    static constexpr int kMaxCaptureSeconds = 180;

    DrawnFxProcessor();
    ~DrawnFxProcessor() override;

    //==============================================================================
    void prepareToPlay (double sampleRate, int blockSize) override;
    void releaseResources() override {}
    bool isBusesLayoutSupported (const BusesLayout&) const override;
    void processBlock (juce::AudioBuffer<float>& b, juce::MidiBuffer&) override  { process (b); }
    void processBlock (juce::AudioBuffer<double>& b, juce::MidiBuffer&) override { process (b); }
    bool supportsDoublePrecisionProcessing() const override { return true; }

    juce::AudioProcessorEditor* createEditor() override;
    bool hasEditor() const override { return true; }
    const juce::String getName() const override { return "DRAWNFX"; }
    bool acceptsMidi() const override { return false; }
    bool producesMidi() const override { return false; }
    double getTailLengthSeconds() const override { return 0.0; }
    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram (int) override {}
    const juce::String getProgramName (int) override { return {}; }
    void changeProgramName (int, const juce::String&) override {}
    void getStateInformation (juce::MemoryBlock&) override;
    void setStateInformation (const void*, int) override;

    //============================================================================== message thread API
    void toggleCapture();
    bool isArmed() const     { return capState.load() == Armed; }
    bool isRecording() const { const int s = capState.load(); return s == Recording || s == StopRequested; }
    double recordedSeconds() const { return captured.load() / hostRate; }

    void play()  { wantPlay.store (1); }
    void stop()  { wantPlay.store (0); }
    void seek (juce::int64 takeSample) { seekRequest.store (takeSample); }
    bool isPlayingInternal() const { return playingUi.load(); }
    juce::int64 playhead() const   { return playheadUi.load(); }

    std::atomic<bool> loop { false }, sync { true }, auditionOriginal { false };
    juce::AudioParameterFloat* mixParam = nullptr;

    Take getTake() const;
    std::vector<dfx::Region> getRegions() const;
    std::shared_ptr<const dfx::Audio> getProcessed() const;
    Settings getSettings() const;
    bool isRendering() const { return rendering.load() || jobPending.load(); }

    // Changes regions and/or settings, then re-renders. Call undoPoint() first for undoable gestures.
    void edit (const std::function<void (dfx::Document&, Settings&)>&, bool needsRender = true);
    void undoPoint() { const juce::ScopedLock l (docLock); doc.beginEdit(); }
    void undo();
    void redo();
    bool canUndo() const { const juce::ScopedLock l (docLock); return doc.canUndo(); }
    bool canRedo() const { const juce::ScopedLock l (docLock); return doc.canRedo(); }
    void deleteTake();
    void setTake (Take);

    void pump() { timerCallback(); } // exposed for tests

private:
    struct PlayData { std::shared_ptr<const dfx::Audio> original, processed; juce::int64 hostStart = -1; };
    enum CaptureState { Idle, Armed, Recording, StopRequested, Done };

    struct CaptureBuffer {
        std::array<std::vector<float>, 2> ch;
        juce::int64 hostStart = -1;
        double ppqStart = 0, bpm = 120, sampleRate = 44100;
        int tsNum = 4, tsDen = 4;
        bool followsTransport = false;
    };

    template <typename T> void process (juce::AudioBuffer<T>&);
    void run() override;
    void timerCallback() override;
    void requestRender();
    void publish (PlayData*);

    // Shared between message and render threads (never touched by the audio thread).
    juce::CriticalSection docLock;
    dfx::Document doc;
    Settings settings;
    Take take;
    std::shared_ptr<const dfx::Audio> processed;
    std::atomic<bool> jobPending { false }, rendering { false }, cancelRender { false };

    // Lock-free hand-over of rendered audio to the audio thread.
    std::atomic<PlayData*> incoming { nullptr }, retired { nullptr };
    PlayData* current = nullptr;
    PlayData* previous = nullptr;

    std::unique_ptr<CaptureBuffer> capture; // allocated on the message thread only while Idle
    std::atomic<int> capState { Idle }, captured { 0 };

    std::atomic<int> wantPlay { -1 };
    std::atomic<juce::int64> seekRequest { -1 }, playheadUi { 0 };
    std::atomic<bool> playingUi { false };

    // Audio thread state.
    double hostRate = 44100.0, internalPos = 0.0, lastPos = 0.0;
    bool internalPlaying = false;
    float swapFade = 1.0f;
    juce::SmoothedValue<float> playGain, mixGain;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (DrawnFxProcessor)
};
