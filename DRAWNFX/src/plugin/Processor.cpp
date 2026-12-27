#include "Processor.h"
#include "Editor.h"

using namespace dfx;

DrawnFxProcessor::DrawnFxProcessor()
    : juce::AudioProcessor (BusesProperties().withInput ("Input", juce::AudioChannelSet::stereo(), true)
                                             .withOutput ("Output", juce::AudioChannelSet::stereo(), true)),
      juce::Thread ("DRAWNFX render")
{
    addParameter (mixParam = new juce::AudioParameterFloat (juce::ParameterID { "mix", 1 }, "Global Mix", 0.0f, 1.0f, 1.0f));
    startThread();
    startTimerHz (30);
}

DrawnFxProcessor::~DrawnFxProcessor()
{
    stopTimer();
    cancelRender.store (true);
    signalThreadShouldExit();
    notify();
    stopThread (10000);
    delete incoming.load();
    delete retired.load();
    delete current;
    delete previous;
}

bool DrawnFxProcessor::isBusesLayoutSupported (const BusesLayout& l) const
{
    const auto out = l.getMainOutputChannelSet();
    return out == l.getMainInputChannelSet()
           && (out == juce::AudioChannelSet::mono() || out == juce::AudioChannelSet::stereo());
}

void DrawnFxProcessor::prepareToPlay (double sampleRate, int)
{
    hostRate = sampleRate;
    playGain.reset (sampleRate, 0.008);
    mixGain.reset (sampleRate, 0.02);
    playGain.setCurrentAndTargetValue (0.0f);
    mixGain.setCurrentAndTargetValue (mixParam->get());
}

//============================================================================== audio thread
// No allocation, locks, file access or blocking calls below.
template <typename T>
void DrawnFxProcessor::process (juce::AudioBuffer<T>& buffer)
{
    juce::ScopedNoDenormals noDenormals;
    const int n = buffer.getNumSamples();
    const int chans = juce::jmin (2, buffer.getNumChannels());
    if (n == 0 || chans == 0) return;

    bool hostPlaying = false;
    juce::int64 hostTime = -1;
    double ppq = 0, bpm = 120;
    int tsNum = 4, tsDen = 4;
    if (auto* ph = getPlayHead())
        if (const auto pos = ph->getPosition())
        {
            hostPlaying = pos->getIsPlaying();
            if (const auto t = pos->getTimeInSamples()) hostTime = *t;
            if (const auto q = pos->getPpqPosition()) ppq = *q;
            if (const auto b = pos->getBpm()) bpm = *b;
            if (const auto s = pos->getTimeSignature()) { tsNum = s->numerator; tsDen = s->denominator; }
        }

    // Pick up newly rendered audio and crossfade to it.
    if (previous == nullptr && retired.load() == nullptr)
        if (auto* next = incoming.exchange (nullptr))
        {
            previous = current;
            current = next;
            swapFade = previous != nullptr ? 0.0f : 1.0f;
        }

    int state = capState.load();
    if (state == Armed && (! sync.load() || getPlayHead() == nullptr || hostPlaying))
    {
        capture->hostStart = hostPlaying ? hostTime : -1;
        capture->ppqStart = hostPlaying ? ppq : 0.0;
        capture->bpm = bpm;
        capture->tsNum = tsNum;
        capture->tsDen = tsDen;
        capture->followsTransport = hostPlaying;
        int expected = Armed;
        if (capState.compare_exchange_strong (expected, Recording)) state = Recording;
    }

    if (state == Recording || state == StopRequested)
    {
        const int pos = captured.load();
        const int room = (int) capture->ch[0].size() - pos;
        const bool transportEnded = capture->followsTransport && ! hostPlaying;
        const int count = (state == StopRequested || transportEnded) ? 0 : juce::jmin (n, room);
        for (int c = 0; c < 2; ++c)
        {
            const T* src = buffer.getReadPointer (juce::jmin (c, chans - 1));
            for (int i = 0; i < count; ++i) capture->ch[(size_t) c][(size_t) (pos + i)] = (float) src[i];
        }
        captured.store (pos + count);
        if (count < n) capState.store (Done);
        playingUi.store (false);
        return; // input is monitored unchanged while capturing
    }

    const PlayData* data = current;
    const double rateRatio = (data != nullptr && data->original != nullptr) ? data->original->sampleRate / hostRate : 1.0;
    const int length = (data != nullptr && data->original != nullptr) ? data->original->size() : 0;

    const auto seekTo = seekRequest.exchange (-1);
    if (seekTo >= 0) { internalPos = (double) seekTo; playGain.setCurrentAndTargetValue (0.0f); }

    const int want = wantPlay.exchange (-1);
    if (want == 1) { internalPlaying = length > 0; if (internalPos >= length - 1) internalPos = 0; }
    if (want == 0) internalPlaying = false;

    const bool following = ! internalPlaying && sync.load() && hostPlaying && hostTime >= 0
                           && data != nullptr && data->hostStart >= 0;
    double pos = internalPlaying ? internalPos
               : following ? (double) (hostTime - data->hostStart) * rateRatio
               : lastPos; // keep reading while fading out

    // A jump (loop point, transport relocation) restarts the fade-in to avoid a click.
    if ((internalPlaying || following) && std::abs (pos - lastPos) > 2.0 * rateRatio)
        playGain.setCurrentAndTargetValue (0.0f);

    mixGain.setTargetValue (auditionOriginal.load() ? 0.0f : mixParam->get());

    for (int i = 0; i < n; ++i)
    {
        const bool inside = (internalPlaying || following) && pos >= 0 && pos < length;
        playGain.setTargetValue (inside ? 1.0f : 0.0f);
        const float pg = playGain.getNextValue();
        const float mix = mixGain.getNextValue();

        if (pg > 0.0f && length > 0)
        {
            const double p = juce::jlimit (0.0, (double) length - 1.0, pos);
            const int a = (int) p, b = juce::jmin (a + 1, length - 1);
            const float f = (float) (p - a);
            auto read = [a, b, f] (const Audio& au, int c)
            {
                const auto& v = au.ch[(size_t) c];
                return v[(size_t) a] + f * (v[(size_t) b] - v[(size_t) a]);
            };
            for (int c = 0; c < chans; ++c)
            {
                const float dry = read (*data->original, c);
                float wet = read (*data->processed, c);
                if (previous != nullptr && a < previous->processed->size() && b < previous->processed->size())
                    wet = swapFade * wet + (1.0f - swapFade) * read (*previous->processed, c);
                const float v = dry + mix * (wet - dry);
                auto* out = buffer.getWritePointer (c);
                out[i] = (T) (out[i] * (T) (1.0f - pg) + (T) (v * pg));
            }
        }

        swapFade = juce::jmin (1.0f, swapFade + (float) (1.0 / (0.02 * hostRate)));

        if (internalPlaying || following) pos += rateRatio;
        else if (pg > 0.0f) pos += rateRatio;

        if (internalPlaying && pos >= length)
        {
            if (loop.load()) { pos = 0; playGain.setCurrentAndTargetValue (0.0f); }
            else internalPlaying = false;
        }
    }

    if (previous != nullptr && swapFade >= 1.0f)
    {
        retired.store (previous); // freed on the message thread
        previous = nullptr;
    }

    if (internalPlaying) internalPos = pos;
    lastPos = pos;
    playingUi.store (internalPlaying);
    playheadUi.store ((internalPlaying || following) ? (juce::int64) pos : (juce::int64) internalPos);
}

//============================================================================== message thread
void DrawnFxProcessor::toggleCapture()
{
    int s = capState.load();
    if (s == Armed && capState.compare_exchange_strong (s, Idle)) { sendChangeMessage(); return; }
    if (s == Recording) { capState.compare_exchange_strong (s, StopRequested); return; }
    if (s == StopRequested) { capState.store (Done); return; } // host stopped calling us
    if (s != Idle) return;

    stop();
    capture = std::make_unique<CaptureBuffer>();
    capture->sampleRate = hostRate;
    for (auto& c : capture->ch) c.assign ((size_t) (hostRate * kMaxCaptureSeconds), 0.0f);
    captured.store (0);
    capState.store (Armed);
    sendChangeMessage();
}

void DrawnFxProcessor::timerCallback()
{
    delete retired.exchange (nullptr);

    if (capState.load() != Done) return;
    const int len = captured.load();
    if (len > 64)
    {
        auto audio = std::make_shared<Audio>();
        audio->sampleRate = capture->sampleRate;
        for (size_t c = 0; c < 2; ++c) audio->ch[c].assign (capture->ch[c].begin(), capture->ch[c].begin() + len);
        setTake ({ audio, capture->hostStart, capture->ppqStart, capture->bpm, capture->tsNum, capture->tsDen });
    }
    capture.reset();
    capState.store (Idle);
    sendChangeMessage();
}

void DrawnFxProcessor::setTake (Take t)
{
    {
        const juce::ScopedLock l (docLock);
        take = std::move (t);
        processed = take.audio;
        doc.reset();
    }
    publish (new PlayData { take.audio, take.audio, take.hostStart });
    seek (0);
    requestRender();
    sendChangeMessage();
}

void DrawnFxProcessor::deleteTake()
{
    stop();
    {
        const juce::ScopedLock l (docLock);
        take = {};
        processed.reset();
        doc.reset();
    }
    publish (new PlayData {}); // empty
    sendChangeMessage();
}

void DrawnFxProcessor::publish (PlayData* d)
{
    // An entry with no audio is valid: the audio thread treats it as length 0.
    if (d->processed == nullptr)
    {
        auto empty = std::make_shared<Audio>();
        d->original = d->processed = empty;
    }
    delete incoming.exchange (d); // replaces a version the audio thread never picked up
}

Take DrawnFxProcessor::getTake() const                  { const juce::ScopedLock l (docLock); return take; }
std::vector<Region> DrawnFxProcessor::getRegions() const { const juce::ScopedLock l (docLock); return doc.regions(); }
Settings DrawnFxProcessor::getSettings() const          { const juce::ScopedLock l (docLock); return settings; }
std::shared_ptr<const Audio> DrawnFxProcessor::getProcessed() const { const juce::ScopedLock l (docLock); return processed; }

void DrawnFxProcessor::edit (const std::function<void (Document&, Settings&)>& fn, bool needsRender)
{
    {
        const juce::ScopedLock l (docLock);
        fn (doc, settings);
    }
    if (needsRender) requestRender();
    sendChangeMessage();
}

void DrawnFxProcessor::undo() { edit ([] (Document& d, Settings&) { d.undo(); }); }
void DrawnFxProcessor::redo() { edit ([] (Document& d, Settings&) { d.redo(); }); }

//============================================================================== render thread
void DrawnFxProcessor::requestRender()
{
    jobPending.store (true);
    cancelRender.store (true);
    notify();
}

void DrawnFxProcessor::run()
{
    while (! threadShouldExit())
    {
        if (! jobPending.load()) { wait (100); continue; }

        rendering.store (true);
        jobPending.store (false);
        cancelRender.store (false);

        Take t;
        std::vector<Region> regions;
        Globals g;
        {
            const juce::ScopedLock l (docLock);
            t = take;
            regions = doc.regions();
            g.intensity = settings.intensity;
            g.bpm = take.bpm;
        }

        if (t.audio != nullptr)
        {
            auto out = std::make_shared<Audio>();
            if (render (*t.audio, regions, g, *out, &cancelRender))
            {
                const juce::ScopedLock l (docLock);
                if (take.audio == t.audio) // the take may have been replaced meanwhile
                {
                    processed = out;
                    publish (new PlayData { t.audio, out, t.hostStart });
                }
            }
        }
        rendering.store (false);
        sendChangeMessage();
    }
}

//============================================================================== project state
namespace {

juce::MemoryBlock encodeFlac (const Audio& a, float scale)
{
    juce::MemoryBlock mb;
    {
        juce::FlacAudioFormat flac;
        std::unique_ptr<juce::OutputStream> stream = std::make_unique<juce::MemoryOutputStream> (mb, false);
        auto writer = flac.createWriterFor (stream, juce::AudioFormatWriterOptions {}
                                                        .withSampleRate (a.sampleRate)
                                                        .withNumChannels (2)
                                                        .withBitsPerSample (24));
        if (writer == nullptr) return {};
        juce::AudioBuffer<float> b (2, a.size());
        for (int c = 0; c < 2; ++c)
        {
            b.copyFrom (c, 0, a.ch[(size_t) c].data(), a.size());
            b.applyGain (c, 0, a.size(), 1.0f / scale);
        }
        writer->writeFromAudioSampleBuffer (b, 0, a.size());
    }
    return mb;
}

std::shared_ptr<Audio> decodeFlac (const juce::MemoryBlock& mb, float scale)
{
    juce::FlacAudioFormat flac;
    std::unique_ptr<juce::AudioFormatReader> reader (flac.createReaderFor (new juce::MemoryInputStream (mb, false), true));
    if (reader == nullptr || reader->lengthInSamples <= 0
        || reader->lengthInSamples > (juce::int64) (reader->sampleRate * DrawnFxProcessor::kMaxCaptureSeconds) + 16)
        return nullptr;
    const int len = (int) reader->lengthInSamples;
    juce::AudioBuffer<float> b (2, len);
    reader->read (&b, 0, len, 0, true, true);
    auto a = std::make_shared<Audio>();
    a->sampleRate = reader->sampleRate;
    for (int c = 0; c < 2; ++c)
    {
        b.applyGain (c, 0, len, scale);
        a->ch[(size_t) c].assign (b.getReadPointer (c), b.getReadPointer (c) + len);
    }
    return a;
}

} // namespace

void DrawnFxProcessor::getStateInformation (juce::MemoryBlock& dest)
{
    juce::ValueTree root ("DRAWNFX");
    root.setProperty ("version", 3, nullptr);
    Take t;
    {
        const juce::ScopedLock l (docLock);
        t = take;
        root.setProperty ("intensity", settings.intensity, nullptr);
        root.setProperty ("amount", settings.amount, nullptr);
        root.setProperty ("fade", settings.fadeMs, nullptr);
        root.setProperty ("brush", settings.brushPx, nullptr);
        root.setProperty ("snap", settings.snap, nullptr);
        root.setProperty ("grid", settings.grid, nullptr);
        for (int i = 0; i < kNumEffects; ++i)
        {
            juce::ValueTree fx ("FX");
            for (int p = 0; p < kMaxParams; ++p) fx.setProperty ("p" + juce::String (p), settings.fx[(size_t) i][(size_t) p], nullptr);
            root.appendChild (fx, nullptr);
        }
        for (const auto& r : doc.regions())
        {
            juce::ValueTree v ("REGION");
            v.setProperty ("id", r.id, nullptr);
            v.setProperty ("type", (int) r.type, nullptr);
            v.setProperty ("start", (juce::int64) r.start, nullptr);
            v.setProperty ("end", (juce::int64) r.end, nullptr);
            v.setProperty ("fade", r.fadeMs, nullptr);
            v.setProperty ("amount", r.amount, nullptr);
            for (int p = 0; p < kMaxParams; ++p) v.setProperty ("p" + juce::String (p), r.params[(size_t) p], nullptr);
            root.appendChild (v, nullptr);
        }
    }
    root.setProperty ("mix", mixParam->get(), nullptr);
    root.setProperty ("loop", loop.load(), nullptr);
    root.setProperty ("sync", sync.load(), nullptr);

    if (t.audio != nullptr)
    {
        float scale = 1.0f;
        for (const auto& c : t.audio->ch) for (float x : c) scale = juce::jmax (scale, std::abs (x));
        root.setProperty ("audio", encodeFlac (*t.audio, scale), nullptr);
        root.setProperty ("scale", scale, nullptr);
        root.setProperty ("hostStart", t.hostStart, nullptr);
        root.setProperty ("ppqStart", t.ppqStart, nullptr);
        root.setProperty ("bpm", t.bpm, nullptr);
        root.setProperty ("tsNum", t.tsNum, nullptr);
        root.setProperty ("tsDen", t.tsDen, nullptr);
    }
    juce::MemoryOutputStream os (dest, false);
    root.writeToStream (os);
}

void DrawnFxProcessor::setStateInformation (const void* data, int size)
{
    const auto root = juce::ValueTree::readFromData (data, (size_t) size);
    if (! root.hasType ("DRAWNFX")) return;

    Settings s;
    s.intensity = root.getProperty ("intensity", 1.0f);
    s.amount    = root.getProperty ("amount", 1.0f);
    s.fadeMs    = root.getProperty ("fade", 12.0f);
    s.brushPx   = root.getProperty ("brush", 28.0f);
    s.snap      = root.getProperty ("snap", false);
    s.grid      = juce::jlimit (0, kNumNotes - 1, (int) root.getProperty ("grid", 3));

    std::vector<Region> regions;
    int fxIndex = 0;
    for (const auto& v : root)
    {
        Params p {};
        for (int i = 0; i < kMaxParams; ++i) p[(size_t) i] = v.getProperty ("p" + juce::String (i), 0.0f);
        if (v.hasType ("FX") && fxIndex < kNumEffects) s.fx[(size_t) fxIndex++] = p;
        if (v.hasType ("REGION"))
            regions.push_back ({ (int) v["id"], (FxType) juce::jlimit (0, kNumEffects - 1, (int) v["type"]),
                                 (juce::int64) v["start"], (juce::int64) v["end"], (float) v["fade"], (float) v["amount"], p });
    }

    // Upgrade projects saved by earlier versions: Mix moved to the end of longer parameter lists.
    if (const int version = root.getProperty ("version", 1); version < 3)
    {
        auto upgrade = [version] (FxType type, Params& p)
        {
            const bool voice = type == FxType::Demon || type == FxType::Angel;
            if (voice && version >= 2) return;
            // Parameter count in the old layout; 0 = unchanged.
            static constexpr int oldCount[kNumEffects] = { 4, 4, 0, 6, 4, 4, 0, 4, 4, 4, 4, 6 };
            const int n = oldCount[(int) type];
            if (n == 0) return;
            auto q = defaultParams (type);
            for (int i = 0; i < n - 1; ++i) q[(size_t) i] = p[(size_t) i];
            q[(size_t) fxSpec (type).numParams - 1] = p[(size_t) n - 1];
            p = q;
        };
        for (int i = 0; i < kNumEffects; ++i) upgrade ((FxType) i, s.fx[(size_t) i]);
        for (auto& r : regions) upgrade (r.type, r.params);
    }

    Take t;
    if (const auto* mb = root["audio"].getBinaryData())
    {
        t.audio = decodeFlac (*mb, root.getProperty ("scale", 1.0f));
        t.hostStart = root.getProperty ("hostStart", -1);
        t.ppqStart = root.getProperty ("ppqStart", 0.0);
        t.bpm = root.getProperty ("bpm", 120.0);
        t.tsNum = root.getProperty ("tsNum", 4);
        t.tsDen = root.getProperty ("tsDen", 4);
    }

    *mixParam = (float) root.getProperty ("mix", 1.0f);
    loop = (bool) root.getProperty ("loop", false);
    sync = (bool) root.getProperty ("sync", true);
    {
        const juce::ScopedLock l (docLock);
        settings = s;
        take = t;
        processed = t.audio;
        doc.restore (std::move (regions));
    }
    publish (new PlayData { t.audio, t.audio, t.hostStart });
    requestRender();
    sendChangeMessage();
}

juce::AudioProcessorEditor* DrawnFxProcessor::createEditor() { return new DrawnFxEditor (*this); }
juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter() { return new DrawnFxProcessor(); }
