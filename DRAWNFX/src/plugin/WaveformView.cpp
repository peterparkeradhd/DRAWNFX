#include "WaveformView.h"

using namespace dfx;

void WaveformView::Peaks::build (std::shared_ptr<const Audio> a)
{
    if (a == source) return;
    source = std::move (a);
    blocks.clear();
    if (source == nullptr) return;
    const int len = source->size();
    blocks.reserve ((size_t) (len / kBlock + 1));
    for (int s = 0; s < len; s += kBlock)
    {
        float lo = 0, hi = 0;
        for (int i = s; i < std::min (len, s + kBlock); ++i)
        {
            const float v = 0.5f * (source->ch[0][(size_t) i] + source->ch[1][(size_t) i]);
            lo = std::min (lo, v); hi = std::max (hi, v);
        }
        blocks.push_back ({ lo, hi });
    }
}

std::pair<float, float> WaveformView::Peaks::range (juce::int64 a, juce::int64 b) const
{
    float lo = 0, hi = 0;
    if (source == nullptr) return { lo, hi };
    a = juce::jlimit<juce::int64> (0, source->size(), a);
    b = juce::jlimit<juce::int64> (a, source->size(), std::max (b, a + 1));
    if (b - a >= kBlock * 2)
        for (auto i = a / kBlock; i < std::min<juce::int64> ((juce::int64) blocks.size(), b / kBlock); ++i)
        {
            lo = std::min (lo, blocks[(size_t) i].first); hi = std::max (hi, blocks[(size_t) i].second);
        }
    else
        for (auto i = a; i < b; ++i)
        {
            const float v = 0.5f * (source->ch[0][(size_t) i] + source->ch[1][(size_t) i]);
            lo = std::min (lo, v); hi = std::max (hi, v);
        }
    return { lo, hi };
}

WaveformView::WaveformView (DrawnFxProcessor& p) : proc (p)
{
    addAndMakeVisible (scroll);
    scroll.setAutoHide (false);
    scroll.addListener (this);
}

void WaveformView::refresh()
{
    const auto previous = take.audio;
    take = proc.getTake();
    regions = proc.getRegions();
    dry.build (take.audio);
    wet.build (proc.getProcessed());
    if (previous != take.audio) fit();
    if (selectedId != 0 && std::none_of (regions.begin(), regions.end(), [this] (const Region& r) { return r.id == selectedId; }))
        select (0);
    repaint();
}

juce::Rectangle<float> WaveformView::waveArea() const
{
    return getLocalBounds().toFloat().withTrimmedTop ((float) kRuler).withTrimmedBottom ((float) kBar);
}

void WaveformView::clampView()
{
    const double w = std::max (1, getWidth());
    const double len = std::max (1, length());
    samplesPerPixel = juce::jlimit (std::min (2.0, len / w), std::max (2.0, len / w), samplesPerPixel);
    viewStart = juce::jlimit (0.0, std::max (0.0, len - w * samplesPerPixel), viewStart);
    scroll.setRangeLimits (0.0, len, juce::dontSendNotification);
    scroll.setCurrentRange (viewStart, w * samplesPerPixel, juce::dontSendNotification);
}

void WaveformView::fit()
{
    targetSpp = 0;
    samplesPerPixel = std::max (1, length()) / (double) std::max (1, getWidth());
    viewStart = 0;
    clampView();
    repaint();
}

void WaveformView::zoom (double factor, float anchorX)
{
    if (anchorX < 0) anchorX = getWidth() * 0.5f;
    const double w = std::max (1, getWidth()), len = std::max (1, length());
    anchorPixel = anchorX;
    anchorSample = xToSample (anchorX);
    targetSpp = juce::jlimit (std::min (2.0, len / w), std::max (2.0, len / w),
                              (targetSpp > 0 ? targetSpp : samplesPerPixel) / factor);
}

void WaveformView::tick()
{
    if (targetSpp > 0)
    {
        samplesPerPixel += (targetSpp - samplesPerPixel) * 0.3;
        if (std::abs (targetSpp - samplesPerPixel) < targetSpp * 0.004) { samplesPerPixel = targetSpp; targetSpp = 0; }
        viewStart = anchorSample - anchorPixel * samplesPerPixel;
        clampView();
        repaint();
        return;
    }
    if (proc.isRecording() || length() == 0) { repaint(); return; }

    // Only the strips around the old and new playhead need redrawing.
    const float px = sampleToX ((double) proc.playhead());
    if (std::abs (px - lastPlayheadX) > 0.2f)
    {
        repaint ((int) lastPlayheadX - 10, 0, 20, getHeight());
        repaint ((int) px - 10, 0, 20, getHeight());
        lastPlayheadX = px;
    }
}

void WaveformView::resized()
{
    scroll.setBounds (0, getHeight() - kBar, getWidth(), kBar);
    clampView();
}

void WaveformView::scrollBarMoved (juce::ScrollBar*, double start) { viewStart = start; repaint(); }

void WaveformView::mouseWheelMove (const juce::MouseEvent& e, const juce::MouseWheelDetails& w)
{
    if (e.mods.isShiftDown() || std::abs (w.deltaX) > std::abs (w.deltaY))
    {
        const float d = std::abs (w.deltaX) > std::abs (w.deltaY) ? w.deltaX : w.deltaY;
        viewStart -= d * getWidth() * samplesPerPixel * 0.4;
        clampView();
        repaint();
    }
    else zoom (std::pow (2.0, (double) w.deltaY * 1.5), e.position.x);
}

double WaveformView::gridSamples() const
{
    const double sr = take.audio != nullptr ? take.audio->sampleRate : 44100.0;
    return sr * 60.0 / std::max (20.0, take.bpm) * kNoteBeats[proc.getSettings().grid];
}

double WaveformView::snapped (double sample, int direction) const
{
    if (! proc.getSettings().snap) return sample;
    const double step = gridSamples();
    // Grid lines are aligned to the host's beat positions, not to the start of the take.
    const double offset = -take.ppqStart / kNoteBeats[proc.getSettings().grid] * step;
    const double k = (sample - offset) / step;
    const double q = direction < 0 ? std::floor (k) : direction > 0 ? std::ceil (k) : std::round (k);
    return offset + q * step;
}

std::pair<juce::int64, juce::int64> WaveformView::brushRange() const
{
    const float half = proc.getSettings().brushPx * 0.5f;
    double a = snapped (xToSample (dragMinX - half), -1);
    double b = snapped (xToSample (dragMaxX + half), 1);
    a = juce::jlimit (0.0, (double) length(), a);
    b = juce::jlimit (0.0, (double) length(), b);
    return { (juce::int64) a, (juce::int64) b };
}

int WaveformView::laneOf (size_t index) const
{
    std::vector<int> lanes;
    for (size_t i = 0; i <= index; ++i)
    {
        int lane = 0;
        for (bool clash = true; clash; )
        {
            clash = false;
            for (size_t j = 0; j < i; ++j)
                if (lanes[j] == lane && regions[j].start < regions[i].end && regions[i].start < regions[j].end)
                { ++lane; clash = true; break; }
        }
        lanes.push_back (lane);
    }
    return lanes.back();
}

int WaveformView::regionAt (juce::Point<float> p) const
{
    const double s = xToSample (p.x);
    const double pad = 5 * samplesPerPixel;
    // The label strips select a specific layer; elsewhere the topmost region wins.
    for (size_t i = regions.size(); i-- > 0;)
    {
        const float top = waveArea().getY() + 3 + laneOf (i) * 17.0f;
        if (p.y >= top && p.y < top + 16 && s >= regions[i].start - pad && s <= regions[i].end + pad) return regions[i].id;
    }
    for (size_t i = regions.size(); i-- > 0;)
        if (s >= regions[i].start - pad && s <= regions[i].end + pad) return regions[i].id;
    return 0;
}

void WaveformView::select (int id)
{
    selectedId = id;
    if (onSelectionChanged) onSelectionChanged();
    repaint();
}

void WaveformView::deleteSelected()
{
    if (selectedId == 0) return;
    const int id = selectedId;
    select (0);
    proc.undoPoint();
    proc.edit ([id] (Document& d, Settings&) { d.remove (id); });
}

void WaveformView::paintRegion (juce::int64 start, juce::int64 end)
{
    if (end - start < 16) return;
    const auto s = proc.getSettings();
    proc.undoPoint();
    int id = 0;
    proc.edit ([&] (Document& d, Settings&)
    {
        id = d.paint ({ 0, effect, start, end, s.fadeMs, s.amount, s.fx[(size_t) effect] });
    });
    select (id);
}

void WaveformView::mouseDown (const juce::MouseEvent& e)
{
    if (length() == 0) return;
    editStarted = false;
    // The second press of a double click is handled by mouseDoubleClick.
    if (e.getNumberOfClicks() > 1 && tool == Tool::Paint && e.mods.isLeftButtonDown() && e.position.y >= kRuler)
    {
        drag = Drag::None;
        return;
    }
    lastWasClickPaint = false;
    dragMinX = dragMaxX = e.position.x;

    if (e.position.y < kRuler)
    {
        drag = Drag::Seek;
        proc.seek ((juce::int64) juce::jlimit (0.0, (double) length() - 1, xToSample (e.position.x)));
        return;
    }
    if (e.mods.isRightButtonDown() || tool == Tool::Erase) { drag = Drag::Erase; repaint(); return; }
    if (tool == Tool::Paint) { drag = Drag::Paint; repaint(); return; }

    const int id = regionAt (e.position);
    select (id);
    drag = Drag::None;
    for (const auto& r : regions)
        if (r.id == id)
        {
            origStart = r.start; origEnd = r.end;
            dragOrigin = xToSample (e.position.x);
            drag = std::abs (e.position.x - sampleToX ((double) r.start)) < 7 ? Drag::TrimStart
                 : std::abs (e.position.x - sampleToX ((double) r.end)) < 7 ? Drag::TrimEnd : Drag::Move;
        }
}

void WaveformView::mouseDrag (const juce::MouseEvent& e)
{
    hoverX = e.position.x;
    dragMinX = std::min (dragMinX, e.position.x);
    dragMaxX = std::max (dragMaxX, e.position.x);

    if (drag == Drag::Seek)
        proc.seek ((juce::int64) juce::jlimit (0.0, (double) length() - 1, xToSample (e.position.x)));

    if ((drag == Drag::Move || drag == Drag::TrimStart || drag == Drag::TrimEnd) && e.getDistanceFromDragStart() > 2)
    {
        if (! editStarted) { proc.undoPoint(); editStarted = true; }
        const double delta = xToSample (e.position.x) - dragOrigin;
        const double minLen = take.audio->sampleRate * 0.01;
        double a = (double) origStart, b = (double) origEnd;
        if (drag == Drag::Move)
        {
            a = juce::jlimit (0.0, (double) length() - (b - a), snapped (a + delta, 0));
            b = a + (double) (origEnd - origStart);
        }
        else if (drag == Drag::TrimStart) a = juce::jlimit (0.0, b - minLen, snapped (a + delta, 0));
        else                              b = juce::jlimit (a + minLen, (double) length(), snapped (b + delta, 0));

        const int id = selectedId;
        proc.edit ([=] (Document& d, Settings&)
        {
            if (auto* r = d.find (id)) { r->start = (juce::int64) a; r->end = (juce::int64) b; }
        }, false); // render once when the mouse is released
        regions = proc.getRegions();
    }
    repaint();
}

void WaveformView::mouseUp (const juce::MouseEvent& e)
{
    const auto mode = drag;
    drag = Drag::None;
    if (mode == Drag::Paint)
    {
        lastWasClickPaint = e.getDistanceFromDragStart() < 3;
        const auto [a, b] = brushRange();
        paintRegion (a, b);
    }
    else if (mode == Drag::Erase)
    {
        const auto [a, b] = brushRange();
        const auto minLen = (juce::int64) (take.audio->sampleRate * 0.005);
        const bool hits = std::any_of (regions.begin(), regions.end(), [a = a, b = b] (const Region& r) { return r.start < b && a < r.end; });
        if (hits)
        {
            proc.undoPoint();
            proc.edit ([a = a, b = b, minLen] (Document& d, Settings&) { d.erase (a, b, minLen); });
        }
    }
    else if (editStarted)
        proc.edit ([] (Document&, Settings&) {});
    repaint();
}

// Double click: paint the whole syllable or phrase under the cursor.
void WaveformView::mouseDoubleClick (const juce::MouseEvent& e)
{
    if (length() == 0 || tool != Tool::Paint || e.mods.isRightButtonDown() || e.position.y < kRuler) return;
    if (lastWasClickPaint) proc.undo(); // replace the brush dab made by the first click
    std::int64_t a = 0, b = 0;
    findSyllable (*take.audio, (std::int64_t) juce::jlimit (0.0, (double) length() - 1, xToSample (e.position.x)), a, b);
    drag = Drag::None;
    paintRegion (a, b);
}

void WaveformView::mouseMove (const juce::MouseEvent& e)
{
    hoverX = e.position.x;
    auto shape = juce::MouseCursor::NormalCursor;
    if (tool == Tool::Select)
        for (const auto& r : regions)
            if (std::abs (hoverX - sampleToX ((double) r.start)) < 7 || std::abs (hoverX - sampleToX ((double) r.end)) < 7)
                shape = juce::MouseCursor::LeftRightResizeCursor;
    setMouseCursor (shape);
    repaint();
}

void WaveformView::mouseExit (const juce::MouseEvent&) { hoverX = -1000; repaint(); }

void WaveformView::paint (juce::Graphics& g)
{
    const auto area = waveArea();
    g.setColour (juce::Colour (0xff0c0f1e));
    g.fillRoundedRectangle (getLocalBounds().toFloat(), 14.0f);
    juce::Path rounded;
    rounded.addRoundedRectangle (getLocalBounds().toFloat(), 14.0f);
    g.reduceClipRegion (rounded);
    g.setColour (juce::Colours::white.withAlpha (0.035f));
    g.fillRect (0, 0, getWidth(), kRuler);

    if (length() == 0)
    {
        g.setColour (theme::cyan);
        g.setFont (theme::font (22.0f, true));
        const juce::String msg = proc.isRecording() ? "RECORDING  " + juce::String (proc.recordedSeconds(), 1) + " s"
                               : proc.isArmed() ? "ARMED - press play in FL Studio" : "Press CAPTURE to record your vocal";
        g.drawText (msg, area, juce::Justification::centred);
        g.setColour (theme::dim);
        g.setFont (theme::font (13.0f));
        g.drawText ("Then paint effects directly onto the waveform. Double-click paints a whole syllable.",
                    area.translated (0, 30), juce::Justification::centred);
        return;
    }

    const double sr = take.audio->sampleRate;
    const float mid = area.getCentreY(), halfH = area.getHeight() * 0.46f;

    // Ruler and grid in bars.beats, aligned to the host timeline.
    const double beat = sr * 60.0 / std::max (20.0, take.bpm) * 4.0 / take.tsDen;
    const double beatOffset = take.ppqStart * take.tsDen / 4.0; // beats before the take
    const double pxPerBeat = beat / samplesPerPixel;
    const int every = pxPerBeat > 40 ? 1 : std::max (1, take.tsNum) * (int) std::ceil (40.0 / std::max (1.0e-3, pxPerBeat * take.tsNum));
    for (auto b = (juce::int64) std::floor (viewStart / beat + beatOffset); ; ++b)
    {
        const float x = sampleToX (((double) b - beatOffset) * beat);
        if (x > getWidth()) break;
        const bool isBar = b % take.tsNum == 0;
        g.setColour (isBar ? theme::line.brighter (0.3f) : theme::line.withAlpha (0.6f));
        g.drawVerticalLine ((int) x, isBar ? 0.0f : area.getY(), area.getBottom());
        if (b % every == 0)
        {
            g.setColour (theme::dim);
            g.setFont (theme::font (11.0f));
            g.drawText (juce::String (b / take.tsNum + 1) + "." + juce::String (b % take.tsNum + 1),
                        (int) x + 4, 3, 50, 18, juce::Justification::left);
        }
    }
    if (proc.getSettings().snap && gridSamples() / samplesPerPixel > 6)
    {
        g.setColour (theme::cyan.withAlpha (0.12f));
        for (double s = snapped (viewStart, -1); sampleToX (s) < getWidth(); s += gridSamples())
            g.drawVerticalLine ((int) sampleToX (s), area.getY(), area.getBottom());
    }

    // Region backgrounds with fade shapes.
    for (const auto& r : regions)
    {
        const float x0 = sampleToX ((double) r.start), x1 = sampleToX ((double) r.end);
        if (x1 < 0 || x0 > getWidth()) continue;
        const juce::Colour c (fxSpec (r.type).colour);
        const float fade = std::min ((x1 - x0) * 0.5f, (float) (r.fadeMs * 0.001 * sr / samplesPerPixel));
        juce::Path shape;
        shape.startNewSubPath (x0, area.getBottom());
        shape.lineTo (x0 + fade, area.getY());
        shape.lineTo (x1 - fade, area.getY());
        shape.lineTo (x1, area.getBottom());
        shape.closeSubPath();
        g.setColour (c.withAlpha (0.08f + 0.14f * r.amount));
        g.fillPath (shape);
        g.setColour (c.withAlpha (0.7f));
        g.strokePath (shape, juce::PathStrokeType (1.0f));
        if (r.id == selectedId)
        {
            g.setColour (juce::Colours::white);
            g.drawRoundedRectangle (x0, area.getY(), x1 - x0, area.getHeight(), 7.0f, 1.5f);
            g.fillRoundedRectangle (x0 - 3, mid - 14, 6, 28, 3);
            g.fillRoundedRectangle (x1 - 3, mid - 14, 6, 28, 3);
        }
    }

    // Waveform as a smooth filled envelope; processed audio is coloured inside regions.
    const auto clip = g.getClipBounds();
    const int firstX = std::max (0, clip.getX() - 2), lastX = std::min (getWidth(), clip.getRight() + 2);
    auto envelopeShape = [&] (const Peaks& peaks, int from, int to)
    {
        std::vector<std::pair<float, float>> v;
        for (int x = from; x <= to; ++x)
        {
            const auto a = (juce::int64) xToSample ((float) x), b = (juce::int64) xToSample ((float) x + 1);
            if (a >= length()) break;
            const auto r = peaks.range (a, b);
            v.push_back ({ mid - std::min (1.0f, r.second) * halfH - 0.6f, mid - std::max (-1.0f, r.first) * halfH + 0.6f });
        }
        juce::Path p;
        if (v.size() < 2) return p;
        p.startNewSubPath ((float) from, v[0].first);
        for (size_t i = 1; i < v.size(); ++i) p.lineTo ((float) (from + (int) i), v[i].first);
        for (size_t i = v.size(); i-- > 0;) p.lineTo ((float) (from + (int) i), v[i].second);
        p.closeSubPath();
        return p;
    };
    auto glowFill = [&] (juce::Colour c)
    {
        juce::ColourGradient grad (c.withAlpha (0.55f), 0, mid - halfH, c.withAlpha (0.55f), 0, mid + halfH, false);
        grad.addColour (0.5, c.brighter (0.35f));
        g.setGradientFill (grad);
    };
    glowFill (theme::blue.interpolatedWith (theme::cyan, 0.4f));
    g.fillPath (envelopeShape (dry, firstX, lastX));

    if (! proc.auditionOriginal.load())
        for (const auto& r : regions)
        {
            const int x0 = std::max (firstX, (int) sampleToX ((double) r.start));
            const int x1 = std::min (lastX, (int) std::ceil (sampleToX ((double) r.end)));
            if (x1 <= x0) continue;
            juce::Graphics::ScopedSaveState save (g);
            g.reduceClipRegion (x0, (int) area.getY(), x1 - x0, (int) area.getHeight());
            // Cover the original, keep a faint outline of it, draw the result.
            g.setColour (juce::Colour (0xff0c0f1e).interpolatedWith (juce::Colour (fxSpec (r.type).colour), 0.16f));
            g.fillRect (x0, (int) area.getY(), x1 - x0, (int) area.getHeight());
            g.setColour (juce::Colours::white.withAlpha (0.16f));
            g.fillPath (envelopeShape (dry, x0, x1));
            glowFill (juce::Colour (fxSpec (r.type).colour));
            g.fillPath (envelopeShape (wet, x0, x1));
        }

    // Labels, stacked where regions overlap.
    g.setFont (theme::font (10.5f, true));
    for (size_t i = 0; i < regions.size(); ++i)
    {
        const float x0 = sampleToX ((double) regions[i].start), x1 = sampleToX ((double) regions[i].end);
        if (x1 < 0 || x0 > getWidth()) continue;
        const juce::Rectangle<float> tag (x0 + 1, area.getY() + 3 + laneOf (i) * 17.0f, std::max (4.0f, x1 - x0 - 2), 15);
        g.setColour (juce::Colour (fxSpec (regions[i].type).colour));
        g.fillRoundedRectangle (tag, 7.5f);
        g.setColour (theme::bg);
        if (tag.getWidth() > 30) g.drawText (fxSpec (regions[i].type).name, tag, juce::Justification::centred, true);
    }

    // Brush preview.
    const bool erasing = drag == Drag::Erase || tool == Tool::Erase;
    const juce::Colour brush = erasing ? theme::red : juce::Colour (fxSpec (effect).colour);
    if (drag == Drag::Paint || drag == Drag::Erase)
    {
        const auto [a, b] = brushRange();
        g.setColour (brush.withAlpha (0.35f));
        g.fillRect (juce::Rectangle<float> (sampleToX ((double) a), area.getY(), sampleToX ((double) b) - sampleToX ((double) a), area.getHeight()));
    }
    else if (tool != Tool::Select && hoverX > -999)
    {
        const float w = proc.getSettings().brushPx;
        g.setColour (brush.withAlpha (0.14f));
        g.fillRoundedRectangle (hoverX - w * 0.5f, area.getY(), w, area.getHeight(), std::min (8.0f, w * 0.5f));
        g.setColour (brush.withAlpha (0.8f));
        g.drawRoundedRectangle (hoverX - w * 0.5f, area.getY(), w, area.getHeight(), std::min (8.0f, w * 0.5f), 1.0f);
    }

    const float px = sampleToX ((double) proc.playhead());
    g.setColour (theme::green.withAlpha (0.10f));
    g.fillRect (px - 5.0f, 0.0f, 10.0f, area.getBottom());
    g.setColour (theme::green.withAlpha (0.28f));
    g.fillRect (px - 2.0f, 0.0f, 4.0f, area.getBottom());
    g.setColour (theme::green);
    g.fillRect (px - 0.75f, 0.0f, 1.5f, area.getBottom());
    g.fillEllipse (px - 4.0f, 2.0f, 8.0f, 8.0f);

    if (proc.isRecording())
    {
        g.setColour (theme::red);
        g.setFont (theme::font (16.0f, true));
        g.drawText ("REC " + juce::String (proc.recordedSeconds(), 1) + " s", area.reduced (8), juce::Justification::bottomRight);
    }
}
