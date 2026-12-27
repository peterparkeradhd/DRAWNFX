#include "Editor.h"
#include "Presets.h"

using namespace dfx;

Knob::Knob()
{
    slider.setSliderStyle (juce::Slider::RotaryHorizontalVerticalDrag);
    slider.setTextBoxStyle (juce::Slider::TextBoxBelow, false, 72, 16);
    slider.setColour (juce::Slider::textBoxOutlineColourId, juce::Colours::transparentBlack);
    slider.setColour (juce::Slider::textBoxTextColourId, theme::text);
    label.setJustificationType (juce::Justification::centred);
    label.setFont (theme::font (11.5f, true));
    addAndMakeVisible (slider);
    addAndMakeVisible (label);
}

void Knob::setup (const juce::String& name, juce::Colour accent)
{
    label.setText (name.toUpperCase(), juce::dontSendNotification);
    slider.setColour (juce::Slider::rotarySliderFillColourId, accent);
    slider.repaint();
}

void Knob::resized()
{
    auto r = getLocalBounds();
    label.setBounds (r.removeFromTop (16));
    slider.setBounds (r);
}

static void percent (juce::Slider& s)
{
    s.textFromValueFunction = [] (double v) { return juce::String (juce::roundToInt (v * 100)) + "%"; };
    s.valueFromTextFunction = [] (const juce::String& t) { return t.getDoubleValue() / 100.0; };
}

void DrawnFxEditor::button (juce::TextButton& b, const juce::String& text, juce::Colour accent, std::function<void()> fn)
{
    b.setButtonText (text);
    b.setColour (juce::TextButton::buttonOnColourId, accent);
    b.onClick = std::move (fn);
    b.setWantsKeyboardFocus (false);
    addAndMakeVisible (b);
}

DrawnFxEditor::DrawnFxEditor (DrawnFxProcessor& p) : juce::AudioProcessorEditor (p), proc (p), wave (p)
{
    setLookAndFeel (&look);
    addAndMakeVisible (wave);
    wave.onSelectionChanged = [this]
    {
        for (const auto& r : proc.getRegions())
            if (r.id == wave.selectedId) wave.effect = r.type;
        sync();
    };

    button (capture, "CAPTURE", theme::red, [this] { proc.toggleCapture(); });
    button (play, "PLAY", theme::green, [this] { proc.play(); });
    button (stop, "STOP", theme::cyan, [this] { proc.stop(); proc.seek (0); });
    button (loop, "LOOP", theme::cyan, [this] { proc.loop = ! proc.loop.load(); sync(); });
    button (syncHost, "SYNC", theme::cyan, [this] { proc.sync = ! proc.sync.load(); sync(); });
    button (paintTool, "PAINT", theme::purple, [this] { setTool (Tool::Paint); });
    button (selectTool, "SELECT", theme::purple, [this] { setTool (Tool::Select); });
    button (eraseTool, "ERASE", theme::red, [this] { setTool (Tool::Erase); });
    button (snap, "SNAP", theme::green, [this] { proc.edit ([] (Document&, Settings& s) { s.snap = ! s.snap; }, false); });
    button (undo, "UNDO", theme::blue, [this] { proc.undo(); });
    button (redo, "REDO", theme::blue, [this] { proc.redo(); });
    button (clearFx, "CLEAR", theme::red, [this]
    {
        proc.undoPoint();
        proc.edit ([] (Document& d, Settings&) { d.clear(); });
    });
    button (deleteTake, "DEL TAKE", theme::red, [this]
    {
        // Needs a second click: removing the recording cannot be undone.
        if (deleteArmed > 0) { deleteArmed = 0; proc.deleteTake(); }
        else deleteArmed = 180;
    });
    button (zoomOut, "-", theme::blue, [this] { wave.zoom (0.5); });
    button (zoomIn, "+", theme::blue, [this] { wave.zoom (2.0); });
    button (zoomFit, "FIT", theme::blue, [this] { wave.fit(); });
    button (ab, "A/B", theme::green, [this] { proc.auditionOriginal = ! proc.auditionOriginal.load(); sync(); });
    button (prevPreset, "<", theme::purple, [this] { loadPreset (std::max (1, presetBox.getSelectedId() - 1)); });
    button (nextPreset, ">", theme::purple, [this] { loadPreset (std::min (presetBox.getNumItems(), presetBox.getSelectedId() + 1)); });
    button (savePresetButton, "SAVE", theme::purple, [this] { savePreset(); });
    button (loadPresetButton, "LOAD", theme::purple, [this] { openPreset(); });

    for (int i = 0; i < kNumNotes; ++i) gridBox.addItem (juce::String ("Grid ") + kNoteNames[i], i + 1);
    gridBox.onChange = [this]
    {
        const int g = gridBox.getSelectedId() - 1;
        if (g >= 0) proc.edit ([g] (Document&, Settings& s) { s.grid = g; }, false);
    };
    addAndMakeVisible (gridBox);

    presetBox.setTextWhenNothingSelected ("Presets");
    presetBox.onChange = [this] { loadPreset (presetBox.getSelectedId()); };
    addAndMakeVisible (presetBox);
    refreshPresetList();

    for (int i = 0; i < kNumEffects; ++i)
        button (fxButtons[(size_t) i], fxSpec ((FxType) i).name, juce::Colour (fxSpec ((FxType) i).colour),
                [this, i] { chooseEffect ((FxType) i); });
    for (auto& b : fxButtons) b.getProperties().set ("tile", true);

    for (auto& k : fxKnobs) addChildComponent (k);
    setupGlobalKnobs();
    buildEffectKnobs();

    setWantsKeyboardFocus (true);
    setResizable (true, true);
    setResizeLimits (980, 640, 1900, 1200);
    setSize (1120, 720);

    proc.addChangeListener (this);
    startTimerHz (60);
    sync();
}

DrawnFxEditor::~DrawnFxEditor()
{
    proc.removeChangeListener (this);
    setLookAndFeel (nullptr);
}

void DrawnFxEditor::setupGlobalKnobs()
{
    // Each gesture on amount/fade with a selected region creates one undo step.
    auto regionKnob = [this] (Knob& k, std::function<void (Settings&, float)> store, std::function<void (Region&, float)> apply)
    {
        k.slider.onDragStart = [this] { if (wave.selectedId != 0) proc.undoPoint(); };
        k.slider.onValueChange = [this, &k, store, apply]
        {
            const float v = (float) k.slider.getValue();
            const int id = wave.selectedId;
            proc.edit ([&] (Document& d, Settings& s)
            {
                store (s, v);
                if (apply != nullptr) if (auto* r = d.find (id)) apply (*r, v);
            }, apply != nullptr && id != 0);
        };
    };

    intensity.setup ("Intensity", theme::green);
    intensity.slider.setRange (0, 1);
    percent (intensity.slider);
    intensity.slider.onValueChange = [this]
    {
        const float v = (float) intensity.slider.getValue();
        proc.edit ([v] (Document&, Settings& s) { s.intensity = v; });
    };

    amount.setup ("Amount", theme::cyan);
    amount.slider.setRange (0, 1);
    percent (amount.slider);
    regionKnob (amount, [] (Settings& s, float v) { s.amount = v; }, [] (Region& r, float v) { r.amount = v; });

    fade.setup ("Fade", theme::cyan);
    fade.slider.setRange (2, 250, 1);
    fade.slider.setSkewFactorFromMidPoint (30);
    fade.slider.setTextValueSuffix (" ms");
    regionKnob (fade, [] (Settings& s, float v) { s.fadeMs = v; }, [] (Region& r, float v) { r.fadeMs = v; });

    brush.setup ("Brush", theme::purple);
    brush.slider.setRange (4, 160, 1);
    brush.slider.setTextValueSuffix (" px");
    regionKnob (brush, [] (Settings& s, float v) { s.brushPx = v; }, nullptr);

    mix.setup ("Global Mix", theme::green);
    mixAttachment = std::make_unique<juce::SliderParameterAttachment> (*proc.mixParam, mix.slider);
    percent (mix.slider);
    mix.slider.updateText();

    for (auto* k : { &intensity, &amount, &fade, &brush, &mix }) addAndMakeVisible (k);
}

void DrawnFxEditor::buildEffectKnobs()
{
    const auto type = wave.effect;
    if ((int) type == builtEffect) return;
    builtEffect = (int) type;
    const auto& spec = fxSpec (type);
    for (int i = 0; i < kMaxParams; ++i)
    {
        auto& k = fxKnobs[(size_t) i];
        k.setVisible (i < spec.numParams);
        if (i >= spec.numParams) continue;
        const auto& ps = spec.params[(size_t) i];
        const juce::String suffix (ps.suffix);
        auto& s = k.slider;
        s.onValueChange = nullptr;
        s.onDragStart = nullptr;
        s.textFromValueFunction = nullptr;
        s.valueFromTextFunction = nullptr;
        s.setTextValueSuffix ({});
        s.setSkewFactor (1.0);
        s.setRange (ps.min, ps.max, ps.step);
        if (ps.skewMid > ps.min) s.setSkewFactorFromMidPoint (ps.skewMid);

        if (suffix == "%") percent (s);
        else if (suffix == "note")
            s.textFromValueFunction = [] (double v) { return juce::String (kNoteNames[juce::jlimit (0, kNumNotes - 1, juce::roundToInt (v))]); };
        else if (suffix == "pattern")
            s.textFromValueFunction = [] (double v) { return juce::String (kPatternNames[juce::jlimit (0, kNumPatterns - 1, juce::roundToInt (v))]); };
        else
        {
            const int decimals = ps.max - ps.min > 50 ? 0 : 1;
            s.textFromValueFunction = [decimals, suffix] (double v) { return juce::String (v, decimals) + suffix; };
        }
        s.setDoubleClickReturnValue (true, ps.def);
        k.setup (ps.name, juce::Colour (spec.colour));
        s.setValue (proc.getSettings().fx[(size_t) type][(size_t) i], juce::dontSendNotification);
        s.updateText();
        s.onDragStart = [this] { if (wave.selectedId != 0) proc.undoPoint(); };
        s.onValueChange = [this, i, type]
        {
            const float v = (float) fxKnobs[(size_t) i].slider.getValue();
            const int id = wave.selectedId;
            proc.edit ([=] (Document& d, Settings& st)
            {
                st.fx[(size_t) type][(size_t) i] = v;
                if (auto* r = d.find (id); r != nullptr && r->type == type) r->params[(size_t) i] = v;
            }, id != 0);
        };
    }
}

void DrawnFxEditor::chooseEffect (FxType t)
{
    // Choosing an effect arms it for painting; the previous selection stays untouched.
    wave.selectedId = 0;
    wave.effect = t;
    if (wave.tool == Tool::Erase) wave.tool = Tool::Paint;
    sync();
}

void DrawnFxEditor::setTool (Tool t)
{
    wave.tool = t;
    sync();
}

void DrawnFxEditor::sync()
{
    wave.refresh();
    const auto s = proc.getSettings();

    // Show the selected region's values, otherwise the settings for the next stroke.
    Params params = s.fx[(size_t) wave.effect];
    float amountValue = s.amount, fadeValue = s.fadeMs;
    for (const auto& r : proc.getRegions())
        if (r.id == wave.selectedId) { params = r.params; amountValue = r.amount; fadeValue = r.fadeMs; wave.effect = r.type; }

    buildEffectKnobs();
    for (int i = 0; i < fxSpec (wave.effect).numParams; ++i)
        fxKnobs[(size_t) i].slider.setValue (params[(size_t) i], juce::dontSendNotification);

    intensity.slider.setValue (s.intensity, juce::dontSendNotification);
    amount.slider.setValue (amountValue, juce::dontSendNotification);
    fade.slider.setValue (fadeValue, juce::dontSendNotification);
    brush.slider.setValue (s.brushPx, juce::dontSendNotification);
    for (auto* k : { &intensity, &amount, &fade, &brush }) k->slider.updateText();

    for (int i = 0; i < kNumEffects; ++i)
        fxButtons[(size_t) i].setToggleState (i == (int) wave.effect, juce::dontSendNotification);
    paintTool.setToggleState (wave.tool == Tool::Paint, juce::dontSendNotification);
    selectTool.setToggleState (wave.tool == Tool::Select, juce::dontSendNotification);
    eraseTool.setToggleState (wave.tool == Tool::Erase, juce::dontSendNotification);
    snap.setToggleState (s.snap, juce::dontSendNotification);
    loop.setToggleState (proc.loop, juce::dontSendNotification);
    syncHost.setToggleState (proc.sync, juce::dontSendNotification);
    ab.setToggleState (! proc.auditionOriginal, juce::dontSendNotification);
    ab.setButtonText (proc.auditionOriginal ? "A: ORIGINAL" : "B: PROCESSED");
    gridBox.setSelectedId (s.grid + 1, juce::dontSendNotification);
    undo.setEnabled (proc.canUndo());
    redo.setEnabled (proc.canRedo());
    repaint();
}

void DrawnFxEditor::timerCallback()
{
    const bool rec = proc.isRecording(), armed = proc.isArmed();
    capture.setButtonText (rec ? "STOP REC" : armed ? "ARMED..." : "CAPTURE");
    capture.setToggleState (rec || armed, juce::dontSendNotification);
    play.setToggleState (proc.isPlayingInternal(), juce::dontSendNotification);
    if (deleteArmed > 0) --deleteArmed;
    deleteTake.setButtonText (deleteArmed > 0 ? "SURE?" : "DEL TAKE");
    wave.tick();

    // Ease the hover highlight of every button.
    for (auto* child : getChildren())
        if (auto* b = dynamic_cast<juce::Button*> (child))
        {
            const float now = (float) b->getProperties().getWithDefault ("hover", 0.0);
            const float target = b->isOver() && b->isEnabled() ? 1.0f : 0.0f;
            if (std::abs (target - now) > 0.001f)
            {
                b->getProperties().set ("hover", std::abs (target - now) < 0.03f ? target : now + (target - now) * 0.22f);
                b->repaint();
            }
        }

    const bool rendering = proc.isRendering();
    if (rendering || wasRendering)
    {
        pulse += 0.09f;
        repaint (170, 0, 190, 56);
    }
    wasRendering = rendering;
}

bool DrawnFxEditor::keyPressed (const juce::KeyPress& k)
{
    const bool cmd = k.getModifiers().isCommandDown();
    if (cmd && (k.getKeyCode() == 'Y' || (k.getKeyCode() == 'Z' && k.getModifiers().isShiftDown()))) { proc.redo(); return true; }
    if (cmd && k.getKeyCode() == 'Z') { proc.undo(); return true; }
    if (k == juce::KeyPress::deleteKey || k == juce::KeyPress::backspaceKey) { wave.deleteSelected(); return true; }
    if (k == juce::KeyPress::spaceKey)
    {
        if (proc.isPlayingInternal()) proc.stop(); else proc.play();
        return true;
    }
    return false;
}

void DrawnFxEditor::refreshPresetList()
{
    presetBox.clear (juce::dontSendNotification);
    int id = 1;
    for (const auto& f : presets::factory()) presetBox.addItem (f.name, id++);
    userPresets = presets::userFolder().findChildFiles (juce::File::findFiles, false, "*.drawnfx");
    userPresets.sort();
    if (! userPresets.isEmpty()) presetBox.addSectionHeading ("User");
    for (const auto& f : userPresets) presetBox.addItem (f.getFileNameWithoutExtension(), id++);
}

void DrawnFxEditor::loadPreset (int index)
{
    if (index <= 0) return;
    const int nf = (int) presets::factory().size();
    if (index <= nf) presets::apply (proc, presets::factory()[(size_t) index - 1].apply);
    else if (index - nf - 1 < userPresets.size())
    {
        if (auto xml = juce::parseXML (userPresets[index - nf - 1]))
            if (xml->hasTagName ("DrawnFxPreset"))
                presets::apply (proc, [&] (Settings& s, float& m) { presets::fromXml (*xml, s, m); });
    }
    presetBox.setSelectedId (index, juce::dontSendNotification);
}

void DrawnFxEditor::savePreset()
{
    presets::userFolder().createDirectory();
    chooser = std::make_unique<juce::FileChooser> ("Save preset", presets::userFolder().getChildFile ("My Preset.drawnfx"), "*.drawnfx");
    chooser->launchAsync (juce::FileBrowserComponent::saveMode | juce::FileBrowserComponent::canSelectFiles
                              | juce::FileBrowserComponent::warnAboutOverwriting,
                          [this] (const juce::FileChooser& fc)
    {
        const auto f = fc.getResult();
        if (f == juce::File()) return;
        presets::toXml (proc.getSettings(), proc.mixParam->get())->writeTo (f.withFileExtension ("drawnfx"));
        refreshPresetList();
    });
}

void DrawnFxEditor::openPreset()
{
    chooser = std::make_unique<juce::FileChooser> ("Load preset", presets::userFolder(), "*.drawnfx");
    chooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
                          [this] (const juce::FileChooser& fc)
    {
        if (auto xml = juce::parseXML (fc.getResult()))
            if (xml->hasTagName ("DrawnFxPreset"))
                presets::apply (proc, [&] (Settings& s, float& m) { presets::fromXml (*xml, s, m); });
    });
}

void DrawnFxEditor::paint (juce::Graphics& g)
{
    g.fillAll (theme::bg);
    // Two soft colour glows behind the header.
    g.setGradientFill ({ theme::purple.withAlpha (0.20f), 90.0f, 0.0f, theme::purple.withAlpha (0.0f), 520.0f, 160.0f, true });
    g.fillRect (getLocalBounds());
    g.setGradientFill ({ theme::blue.withAlpha (0.13f), (float) getWidth(), 0.0f, theme::blue.withAlpha (0.0f), getWidth() - 430.0f, 140.0f, true });
    g.fillRect (getLocalBounds());

    g.setFont (theme::font (27.0f, true));
    g.setColour (juce::Colours::white);
    g.drawText ("DRAWN", 18, 8, 120, 36, juce::Justification::left);
    const int fxX = 18 + juce::roundToInt (juce::GlyphArrangement::getStringWidth (g.getCurrentFont(), "DRAWN"));
    g.setGradientFill ({ theme::green, (float) fxX, 10.0f, theme::cyan, (float) fxX + 40.0f, 40.0f, false });
    g.drawText ("FX", fxX + 2, 8, 60, 36, juce::Justification::left);

    const bool rendering = proc.isRendering();
    const float alpha = rendering ? 0.55f + 0.45f * std::sin (pulse) : 1.0f;
    g.setColour (rendering ? theme::green.withAlpha (alpha) : theme::dim);
    g.fillEllipse (178.0f, 23.0f, 6.0f, 6.0f);
    g.setFont (theme::font (10.5f, true));
    g.drawText (rendering ? "RENDERING" : "VOCAL PAINT ENGINE", 190, 8, 150, 36, juce::Justification::left);

    for (auto r : { toolGroups[0], toolGroups[1], toolGroups[2], toolGroups[3], toolGroups[4] })
    {
        g.setColour (juce::Colours::white.withAlpha (0.035f));
        g.fillRoundedRectangle (r.toFloat().expanded (2.0f, 1.0f), r.getHeight() * 0.5f + 1.0f);
    }
    theme::card (g, fxPanel.toFloat());
    theme::card (g, globalPanel.toFloat());

    const juce::Colour accent (fxSpec (wave.effect).colour);
    g.setColour (accent);
    g.fillEllipse ((float) fxPanel.getX() + 14, (float) fxPanel.getY() + 11, 7, 7);
    g.setFont (theme::font (12.5f, true));
    g.setColour (juce::Colours::white);
    g.drawText (fxSpec (wave.effect).name, fxPanel.reduced (28, 6).removeFromTop (17), juce::Justification::left);
    g.setColour (theme::dim);
    g.setFont (theme::font (11.0f));
    const int nameW = juce::roundToInt (juce::GlyphArrangement::getStringWidth (theme::font (12.5f, true), fxSpec (wave.effect).name));
    g.drawText (wave.selectedId != 0 ? "selected region" : "next stroke",
                fxPanel.reduced (28, 6).removeFromTop (17).withTrimmedLeft (nameW + 10), juce::Justification::left);
    g.setFont (theme::font (12.5f, true));
    g.drawText ("GLOBAL", globalPanel.reduced (14, 6).removeFromTop (17), juce::Justification::left);
}

void DrawnFxEditor::resized()
{
    auto r = getLocalBounds();

    auto top = r.removeFromTop (52).reduced (8, 11);
    ab.setBounds (top.removeFromRight (120));
    top.removeFromRight (12);
    loadPresetButton.setBounds (top.removeFromRight (58));
    savePresetButton.setBounds (top.removeFromRight (58));
    nextPreset.setBounds (top.removeFromRight (30));
    presetBox.setBounds (top.removeFromRight (180));
    prevPreset.setBounds (top.removeFromRight (30));

    auto bar = r.removeFromTop (40).reduced (8, 5);
    auto place = [&bar] (juce::Component& c, int w, int gap = 0) { c.setBounds (bar.removeFromLeft (w)); bar.removeFromLeft (gap); };
    toolGroups[0] = bar.withWidth (86 + 52 * 4);
    place (capture, 86);
    place (play, 52);
    place (stop, 52);
    place (loop, 52);
    place (syncHost, 52, 10);
    toolGroups[1] = bar.withWidth (58 + 62 + 58);
    place (paintTool, 58);
    place (selectTool, 62);
    place (eraseTool, 58, 10);
    toolGroups[2] = bar.withWidth (52 + 96);
    place (snap, 52);
    place (gridBox, 96, 10);
    zoomFit.setBounds (bar.removeFromRight (40));
    zoomIn.setBounds (bar.removeFromRight (28));
    zoomOut.setBounds (bar.removeFromRight (28));
    toolGroups[4] = zoomOut.getBounds().getUnion (zoomFit.getBounds());
    bar.removeFromRight (8);
    toolGroups[3] = bar.withWidth (52 + 52 + 56 + 74);
    place (undo, 52);
    place (redo, 52);
    place (clearFx, 56);
    place (deleteTake, 74);

    auto bottom = r.removeFromBottom (144).reduced (10, 8);
    globalPanel = bottom.removeFromRight (440);
    bottom.removeFromRight (8);
    fxPanel = bottom;

    auto fxRow = r.removeFromBottom (48).reduced (8, 3);
    const float w = fxRow.getWidth() / (float) kNumEffects;
    for (int i = 0; i < kNumEffects; ++i)
        fxButtons[(size_t) i].setBounds (fxRow.getX() + juce::roundToInt (i * w), fxRow.getY(),
                                         juce::roundToInt ((i + 1) * w) - juce::roundToInt (i * w), fxRow.getHeight());

    wave.setBounds (r.reduced (10, 4));

    auto fxArea = fxPanel.reduced (8, 6).withTrimmedTop (18);
    const int kw = std::min (104, fxArea.getWidth() / kMaxParams);
    for (auto& k : fxKnobs) k.setBounds (fxArea.removeFromLeft (kw));

    auto gArea = globalPanel.reduced (6, 6).withTrimmedTop (18);
    const int gw = gArea.getWidth() / 5;
    for (auto* k : { &intensity, &amount, &fade, &brush, &mix }) k->setBounds (gArea.removeFromLeft (gw));
}
