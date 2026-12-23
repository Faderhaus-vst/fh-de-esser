#pragma once

// FH De-Esser im Look der FH Profi-Linie (kit/FhPro.h). Vorlage: profi-linie-handoff, Abschnitt "FH De-Esser",
// mockups/quelle/DeEsser.dc.html (Maße in Design-Pixeln des Inhalts 960 x 520).
//
//   oben    Verlauf (0..920 x 172): Pegel des Zischbands grau, Absenkung als Akzent-Striche von oben, Threshold-Linie
//           mit Chip (senkrecht ziehen), rechts GR-Balken
//   Mitte   Band-Anzeige 1..20 kHz (186..352): Balken-Spektrum des Eingangs, im Band HP-LP in Akzent, Glockenkurve des
//           Erkennungsfilters, HP- und LP-Chips waagerecht ziehen
//   unten   Konsole (166 hoch): Mode und Process als Pillen, Threshold als Ring, Range/High-Pass/Low-Pass,
//           Stereo Link und Lookahead als Bogenschieber, LISTEN

#include "FhPro.h"
#include "DeEsserDsp.h"
#include "FhSmooth.h"
#include <array>
#include <functional>
#include <memory>
#include <vector>

namespace deesserui
{
    namespace pro = pb::pro;

    struct Frame
    {
        float inDb = -100.0f, keyDb = -100.0f, grDb = 0.0f;
    };

    //==============================================================================
    /** Abgriff des Eingangs für das Balken-Spektrum: der Audio-Thread schreibt Mono-Samples in einen Ring, die Anzeige
        liest die letzten 2048 (ohne Sperren; ein zerrissener Block stört nur ein Bild). */
    class SpectrumTap
    {
    public:
        static constexpr int size = 4096, fftOrder = 11, fftSize = 1 << fftOrder;

        void push (const juce::AudioBuffer<float>& b) noexcept
        {
            const int n = b.getNumSamples(), chans = juce::jmin (2, b.getNumChannels());
            if (chans == 0)
                return;
            int w = write.load (std::memory_order_relaxed);
            for (int i = 0; i < n; ++i)
            {
                float v = 0.0f;
                for (int c = 0; c < chans; ++c)
                    v += b.getSample (c, i);
                ring[(size_t) w] = v / (float) chans;
                w = (w + 1) & (size - 1);
            }
            write.store (w, std::memory_order_release);
        }

        void push (const float* data, int n) noexcept
        {
            int w = write.load (std::memory_order_relaxed);
            for (int i = 0; i < n; ++i)
            {
                ring[(size_t) w] = data[i];
                w = (w + 1) & (size - 1);
            }
            write.store (w, std::memory_order_release);
        }

        /** Die letzten fftSize Samples (älteste zuerst). */
        void latest (std::array<float, fftSize>& out) const noexcept
        {
            const int w = write.load (std::memory_order_acquire);
            for (int i = 0; i < fftSize; ++i)
                out[(size_t) i] = ring[(size_t) ((w - fftSize + i + size) & (size - 1))];
        }

        std::atomic<double> sampleRate { 48000.0 };

    private:
        std::array<float, size> ring {};
        std::atomic<int> write { 0 };
    };

    //==============================================================================
    /** Anzeige über die ganze Inhaltsfläche bis zur Konsole: Verlauf, GR-Balken und Band-Anzeige. */
    class Display : public juce::Component, public juce::SettableTooltipClient
    {
    public:
        static constexpr int numBars = 46;

        Display (juce::AudioProcessorValueTreeState& p, SpectrumTap& t)
            : tap (t), threshold (p, "threshold"), hp (p, "hp"), lp (p, "lp")
        {
            frames.resize (numFrames);
            bars.fill (0.0f);
        }

        void push (const Frame& f)
        {
            frames[(size_t) write] = f;
            write = (write + 1) % numFrames;
        }

        const Frame& at (int k) const     { return frames[(size_t) ((write + k) % numFrames)]; }

        /** Höchste Absenkung der letzten 10 Bilder (GR-Balken, Segmentring). */
        float recentPeakGr() const
        {
            float m = 0.0f;
            for (int k = numFrames - 10; k < numFrames; ++k)
                m = juce::jmax (m, at (k).grDb);
            return m;
        }

        /** Spektrum aus dem Abgriff rechnen und glätten (Anstieg schnell, Abfall ~300 ms; dt = Sekunden seit dem letzten Bild). */
        void updateSpectrum (double dt, bool immediate)
        {
            std::array<float, SpectrumTap::fftSize> buf;
            tap.latest (buf);
            for (int i = 0; i < SpectrumTap::fftSize; ++i)
                fftData[(size_t) i] = buf[(size_t) i] * window[(size_t) i];
            std::fill (fftData.begin() + SpectrumTap::fftSize, fftData.end(), 0.0f);
            fft.performFrequencyOnlyForwardTransform (fftData.data());

            const double sr = juce::jmax (8000.0, tap.sampleRate.load());
            const float binHz = (float) (sr / SpectrumTap::fftSize);
            for (int i = 0; i < numBars; ++i)
            {
                const float f0 = 1000.0f * std::pow (20.0f, (float) i / numBars), f1 = 1000.0f * std::pow (20.0f, (float) (i + 1) / numBars);
                const int b0 = juce::jlimit (1, SpectrumTap::fftSize / 2 - 1, (int) std::floor (f0 / binHz));
                const int b1 = juce::jlimit (b0, SpectrumTap::fftSize / 2 - 1, (int) std::ceil (f1 / binHz));
                float m = 0.0f;
                for (int b = b0; b <= b1; ++b)
                    m = juce::jmax (m, fftData[(size_t) b]);
                const float db = juce::Decibels::gainToDecibels (m * 4.0f / (float) SpectrumTap::fftSize, -120.0f);
                const float lv = juce::jlimit (0.0f, 1.0f, (db + 84.0f) / 66.0f);
                auto& shown = bars[(size_t) i];
                shown = immediate ? lv : lv > shown ? shown + (lv - shown) * pb::smooth::approach (dt, 25.0f) : juce::jmax (lv, shown - 1.05f * (float) dt);
            }
        }

        bool hitTest (int, int y) override   { return y < 354; }

        void paint (juce::Graphics& g) override
        {
            const auto& look = pro::lookOf (*this);
            const auto& T = look.tokens();
            const auto acc = look.acc();
            const auto lf = pro::font (10.0f, pro::Weight::semiBold, 0.0f, true);

            //--- Verlauf -----------------------------------------------------------------
            for (float d : { 0.0f, -12.0f, -24.0f, -36.0f, -48.0f })
            {
                g.setColour (T.grid);
                g.fillRect (juce::Rectangle<float> (0.0f, LY (d) - 0.5f, W, 1.0f));
                pro::drawText (g, d == 0.0f ? juce::String ("0") : pro::fmt::realMinus (juce::String ((int) d)),
                               { W - 46.0f, LY (d) + 2.0f, 40.0f, pro::lineHeight (10.0f) }, lf, T.faint, juce::Justification::centredRight);
            }

            const float dx = W / (float) (numFrames - 1);
            juce::Path in;
            in.startNewSubPath (0.0f, HH);
            historyPts.resize ((size_t) numFrames);
            for (int k = 0; k < numFrames; ++k)
                historyPts[(size_t) k] = { (float) k * dx, LY (at (k).keyDb) };
            pb::smooth::addCurve (in, historyPts, false);
            in.lineTo (W, HH);
            in.closeSubPath();
            g.setColour (look.dark ? juce::Colour (154, 163, 174).withAlpha (0.12f) : juce::Colour (90, 98, 110).withAlpha (0.10f));
            g.fillPath (in);
            g.setColour (look.dark ? juce::Colour (200, 206, 214).withAlpha (0.4f) : juce::Colour (60, 66, 74).withAlpha (0.35f));
            g.strokePath (in, juce::PathStrokeType (1.1f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));

            // Absenkung: Akzent-Striche von oben (jedes zweite Bild)
            for (int k = 0; k < numFrames; k += 2)
            {
                const float gr = at (k).grDb;
                if (gr <= 0.2f)
                    continue;
                g.setColour (acc.withAlpha (0.45f + 0.55f * juce::jmin (1.0f, gr / 12.0f)));
                g.fillRoundedRectangle ({ (float) k * dx - 1.5f, 0.0f, 4.0f, juce::jmin (HH, gr / 24.0f * HH * 1.6f) }, 2.0f);
            }

            // Threshold-Linie (gestrichelt) und Chip
            {
                juce::Path line, dashed;
                line.startNewSubPath (0.0f, LY (threshold.plain()));
                line.lineTo (W, LY (threshold.plain()));
                const float dash[] = { 7.0f, 6.0f };
                juce::PathStrokeType (thHot || drag == Drag::threshold ? 2.0f : 1.4f).createDashedStroke (dashed, line, dash, 2);
                g.setColour (acc);
                g.fillPath (dashed);
            }

            // GR-Balken
            const float pk = recentPeakGr();
            g.setColour (T.track);
            g.fillRoundedRectangle ({ 936.0f, 10.0f, 8.0f, 160.0f }, 4.0f);
            const float gh = juce::jmin (160.0f, pk / 24.0f * 160.0f);
            if (gh > 0.5f)
            {
                g.setColour (acc);
                g.fillRoundedRectangle ({ 936.0f, 10.0f, 8.0f, juce::jmax (gh, 8.0f) }, 4.0f);
            }
            pro::drawText (g, "GR", { 918.0f, 172.0f, 40.0f, pro::lineHeight (9.5f) }, pro::font (9.5f, pro::Weight::bold, 0.08f), T.faint);

            //--- Band-Anzeige ------------------------------------------------------------
            g.setColour (look.dark ? juce::Colours::white.withAlpha (0.025f) : juce::Colours::black.withAlpha (0.025f));
            g.fillRect (juce::Rectangle<float> (0.0f, 186.0f, 960.0f, 166.0f));

            const std::pair<float, const char*> freqs[] = { { 1000.0f, "1k" }, { 2000.0f, "2k" }, { 5000.0f, "5k" }, { 10000.0f, "10k" }, { 20000.0f, "20k" } };
            for (auto& [fr, l] : freqs)
            {
                g.setColour (T.grid);
                g.fillRect (juce::Rectangle<float> (BX (fr) - 0.5f, 190.0f, 1.0f, BB - 190.0f));
                pro::drawText (g, l, { juce::jmin (BX (fr) + 4.0f, 925.0f), 192.0f, 40.0f, pro::lineHeight (10.0f) }, lf, T.faint,
                               juce::Justification::centredLeft);
            }

            const float hpHz = hp.plain(), lpHz = lp.plain();
            juce::Path curve;
            float top = BB;
            for (int i = 0; i <= 120; ++i)
            {
                const float fr = 1000.0f * std::pow (20.0f, (float) i / 120.0f);
                const float y = BB - (BB - BT - 8.0f) * resp (fr, hpHz, lpHz);
                top = juce::jmin (top, y);
                if (i == 0) curve.startNewSubPath (BX (fr), y); else curve.lineTo (BX (fr), y);
            }
            auto fill = curve;
            fill.lineTo (BX (20000.0f), BB);
            fill.lineTo (BX (1000.0f), BB);
            fill.closeSubPath();
            g.setGradientFill (juce::ColourGradient::vertical (acc.withAlpha (look.dark ? 0.30f : 0.22f), top, acc.withAlpha (0.02f), BB));
            g.fillPath (fill);

            for (int i = 0; i < numBars; ++i)
            {
                const float f0 = 1000.0f * std::pow (20.0f, (float) i / numBars), f1 = 1000.0f * std::pow (20.0f, (float) (i + 1) / numBars);
                const float fm = std::sqrt (f0 * f1), lv = bars[(size_t) i], h = lv * (BB - BT - 14.0f);
                const bool inB = fm >= hpHz && fm <= lpHz;
                g.setColour (inB ? acc.withAlpha (0.35f + 0.5f * lv)
                                 : (look.dark ? juce::Colour (0xff8a929c).withAlpha (0.22f) : juce::Colour (0xff9aa1aa).withAlpha (0.3f)));
                g.fillRoundedRectangle ({ BX (f0) + 1.0f, BB - h, BX (f1) - BX (f0) - 2.0f, h }, 1.5f);
            }

            g.setColour (acc.withAlpha (0.16f));
            g.strokePath (curve, juce::PathStrokeType (6.0f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
            g.setColour (look.dark ? pro::mix (juce::Colours::white, acc, 0.45f) : acc);
            g.strokePath (curve, juce::PathStrokeType (2.0f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));

            for (float hz : { hpHz, lpHz })
            {
                juce::Path l, d;
                l.startNewSubPath (BX (hz), 190.0f);
                l.lineTo (BX (hz), BB);
                const float dash[] = { 3.0f, 4.0f };
                juce::PathStrokeType (1.0f).createDashedStroke (d, l, dash, 2);
                g.setColour (acc);
                g.fillPath (d);
            }

            //--- Chips -------------------------------------------------------------------
            pro::drawChip (g, thChipPos(), thChipText(), look);

            for (auto* r : { &hp, &lp })
            {
                const auto b = bandChip (*r);
                const bool hot = bandHot == r || dragBand == r;
                juce::Path p;
                p.addRoundedRectangle (b.reduced (0.5f), 11.0f);
                if (hot)
                    juce::DropShadow (look.A (0.35f), 10, {}).drawForPath (g, p);
                g.setColour (look.dark ? juce::Colour (0xff16181b) : juce::Colours::white);
                g.fillPath (p);
                g.setColour (acc);
                g.strokePath (p, juce::PathStrokeType (hot ? 1.5f : 1.0f));
                const auto dot = juce::Rectangle<float> (7.0f, 7.0f).withCentre ({ b.getX() + 9.0f + 3.5f, b.getCentreY() });
                juce::Path dp;
                dp.addEllipse (dot);
                juce::DropShadow (acc, 6, {}).drawForPath (g, dp);
                g.setColour (acc);
                g.fillPath (dp);
                pro::drawText (g, bandChipText (*r), b.withTrimmedLeft (9.0f + 7.0f + 6.0f).withTrimmedRight (9.0f), bandFont(), T.text,
                               juce::Justification::centredLeft);
            }
        }

        //--- Maus --------------------------------------------------------------------
        void mouseMove (const juce::MouseEvent& e) override
        {
            const bool th = onThreshold (e.position);
            auto* b = bandAt (e.position);
            if (th != thHot || b != bandHot)
            {
                thHot = th;
                bandHot = b;
                setMouseCursor (b != nullptr ? juce::MouseCursor::LeftRightResizeCursor
                                             : th ? juce::MouseCursor::UpDownResizeCursor : juce::MouseCursor::NormalCursor);
                repaint();
            }
        }

        void mouseExit (const juce::MouseEvent&) override   { thHot = false; bandHot = nullptr; repaint(); }

        void mouseDown (const juce::MouseEvent& e) override
        {
            dragBand = bandAt (e.position);
            drag = dragBand != nullptr ? Drag::band : onThreshold (e.position) ? Drag::threshold : Drag::none;
            if (drag == Drag::threshold)
            {
                start = threshold.plain();
                threshold.begin();
            }
            else if (drag == Drag::band)
            {
                start = BX (dragBand->plain());
                dragBand->begin();
            }
        }

        void mouseDrag (const juce::MouseEvent& e) override
        {
            const float fine = e.mods.isShiftDown() ? pro::interact::fineFactor : 1.0f;
            if (drag == Drag::threshold)
                threshold.setPlain (juce::jlimit (-60.0f, 0.0f, start - (float) e.getDistanceFromDragStartY() * 60.0f / HH * fine));
            else if (drag == Drag::band)
                dragBand->setPlain (BF (start + (float) e.getDistanceFromDragStartX() * fine));
            repaint();
        }

        void mouseUp (const juce::MouseEvent&) override
        {
            if (drag == Drag::threshold)
                threshold.end();
            else if (drag == Drag::band)
                dragBand->end();
            drag = Drag::none;
            dragBand = nullptr;
            repaint();
        }

        void mouseDoubleClick (const juce::MouseEvent& e) override
        {
            if (auto* b = bandAt (e.position))
                b->reset();
            else if (onThreshold (e.position))
                threshold.reset();
        }

        juce::String getTooltip() override
        {
            const auto p = getMouseXYRelative().toFloat();
            if (p.y >= 186.0f)              return pb::tr ("tip.band");
            if (p.x >= 926.0f)              return pb::tr ("tip.meter");
            return pb::tr ("tip.history");
        }

    private:
        static constexpr int numFrames = 180;   // 6 s bei 30 Hz
        static constexpr float W = 920.0f, HH = 172.0f, BT = 204.0f, BB = 340.0f;

        static float LY (float db)   { return juce::jlimit (4.0f, HH, -db / 60.0f * HH); }
        static float BX (float fr)   { return std::log (juce::jmax (1.0f, fr) / 1000.0f) / std::log (20.0f) * 940.0f + 10.0f; }
        static float BF (float x)    { return 1000.0f * std::pow (20.0f, (x - 10.0f) / 940.0f); }
        static float resp (float fr, float hpHz, float lpHz)
        {
            return 1.0f / (1.0f + std::pow (hpHz / fr, 4.0f)) / (1.0f + std::pow (fr / lpHz, 4.0f));
        }

        static juce::Font bandFont()       { return pro::font (11.0f, pro::Weight::bold, 0.0f, true); }
        juce::String thChipText() const    { return pb::tr ("param.threshold") + " " + threshold.text(); }
        juce::Point<float> thChipPos() const { return { 14.0f, juce::jmax (4.0f, LY (threshold.plain()) - 11.0f) }; }

        juce::String bandChipText (const pro::ParamRef& r) const
        {
            return pb::tr (&r == &hp ? "label.hp" : "label.lp") + " " + r.text();
        }

        juce::Rectangle<float> bandChip (const pro::ParamRef& r) const
        {
            const float w = std::ceil (9.0f + 7.0f + 6.0f + pro::textWidth (bandFont(), bandChipText (r)) + 9.0f + 2.0f);
            const float x = juce::jlimit (40.0f, 880.0f, BX (r.plain()));
            return { x - w * 0.5f, BT + 10.0f, w, 22.0f };
        }

        bool onThreshold (juce::Point<float> p) const
        {
            if (pro::chipBounds (thChipPos(), thChipText(), pro::ChipStyle::accent).expanded (2.0f).contains (p))
                return true;
            return p.x < W && p.y < 182.0f && std::abs (p.y - LY (threshold.plain())) < 6.0f;
        }

        pro::ParamRef* bandAt (juce::Point<float> p)
        {
            for (auto* r : { &lp, &hp })
                if (bandChip (*r).expanded (2.0f).contains (p))
                    return r;
            if (p.y >= 190.0f && p.y <= BB)
                for (auto* r : { &lp, &hp })
                    if (std::abs (p.x - BX (r->plain())) < 5.0f)
                        return r;
            return nullptr;
        }

        enum class Drag { none, threshold, band };
        SpectrumTap& tap;
        pro::ParamRef threshold, hp, lp;
        std::vector<Frame> frames;
        std::vector<juce::Point<float>> historyPts;
        int write = 0;
        std::array<float, numBars> bars {};
        juce::dsp::FFT fft { SpectrumTap::fftOrder };
        std::array<float, SpectrumTap::fftSize> window = []
        {
            std::array<float, SpectrumTap::fftSize> w;
            for (size_t i = 0; i < w.size(); ++i)   // Hann
                w[i] = 0.5f - 0.5f * std::cos (juce::MathConstants<float>::twoPi * (float) i / (float) (w.size() - 1));
            return w;
        }();
        std::array<float, 2 * SpectrumTap::fftSize> fftData {};
        Drag drag = Drag::none;
        pro::ParamRef* dragBand = nullptr;
        pro::ParamRef* bandHot = nullptr;
        float start = 0.0f;
        bool thHot = false;
    };

    //==============================================================================
    /** Beschriftungen MODE und PROCESS über den Pillen (Konsole links). */
    class Captions : public juce::Component
    {
    public:
        Captions()   { setInterceptsMouseClicks (false, false); }

        void paint (juce::Graphics& g) override
        {
            const auto& T = pro::lookOf (*this).tokens();
            const auto f = pro::font (10.5f, pro::Weight::bold, 0.13f);
            const float h = pro::lineHeight (10.5f);
            pro::drawText (g, pro::upper (pb::tr ("param.mode")), { 0.0f, 0.0f, 200.0f, h }, f, T.muted, juce::Justification::centredLeft);
            pro::drawText (g, pro::upper (pb::tr ("param.band")), { 0.0f, secondY, 200.0f, h }, f, T.muted, juce::Justification::centredLeft);
        }

        float secondY = 59.0f;
    };

    //==============================================================================
    class Editor : public pro::Editor
    {
    public:
        Editor (pb::Processor& p, std::function<Frame()> pollFrame, SpectrumTap& tap, const std::vector<Frame>& demo)
            : pro::Editor (p, pro::accentFor ("De-Esser")), poll (std::move (pollFrame)),
              display (p.params, tap),
              mode (p.params, "mode"), process (p.params, "band"),
              threshold (p.params, "threshold"),
              range (p.params, "range", 70), hp (p.params, "hp", 60), lp (p.params, "lp", 60),
              link (p.params, "link", 90), lookahead (p.params, "lookahead", 90),
              listen (p.params, "listen", "label.listen")
        {
            for (auto& f : demo)
                display.push (f);

            auto& c = content();
            c.addAndMakeVisible (display);
            c.addAndMakeVisible (shade);
            c.addAndMakeVisible (captions);
            for (juce::Component* comp : std::initializer_list<juce::Component*> { &mode, &process, &threshold, &range, &hp, &lp, &link, &lookahead, &listen })
                c.addAndMakeVisible (comp);

            mode.setTooltipKey ("tip.mode");
            process.setTooltipKey ("tip.process");
            link.setTooltipKey ("tip.link");
            lookahead.setTooltipKey ("tip.lookahead");
            listen.setTooltipKey ("tip.listen");

            setHintKey ("hint.drag");
            layoutContent();
            display.updateSpectrum (0.0, true);
            tick();
            clock = std::make_unique<pb::smooth::FrameClock> (display, [this] (double dt)
            {
                display.updateSpectrum (dt, false);
                display.repaint (0, 186, designW, 354 - 186);
            });
        }

    protected:
        void layoutContent() override
        {
            // Konsole: 166 hoch am unteren Rand (Oberkante 354), Maße aus DeEsser.dc.html
            constexpr int top = contentH - 166;
            display.setBounds (0, 0, designW, contentH);
            shade.setBounds (0, top, designW, 166);

            const int capH = (int) std::ceil (pro::lineHeight (10.5f));
            captions.setBounds (24, top + 22, 200, 100);
            captions.secondY = (float) (capH + 6 + 24 + 6 + 10);
            mode.setBounds (24, top + 22 + capH + 6, mode.preferredSize().x, 24);
            process.setBounds (24, top + 22 + (int) captions.secondY + capH + 6, process.preferredSize().x, 24);

            threshold.setTopCentre (255, top + 4);
            range.setTopCentre (388, top + 18);
            hp.setTopCentre (515, top + 24);
            lp.setTopCentre (628, top + 24);
            link.setTopCentre (770, top + 20);
            lookahead.setTopCentre (770, top + 92);
            listen.setTopCentre (892, top + 62);
        }

        void tick() override
        {
            if (poll)
                display.push (poll());
            threshold.setActivityDb (display.recentPeakGr());
            display.repaint (0, 0, designW, 354);
        }

    private:
        std::function<Frame()> poll;
        Display display;
        pro::ConsoleShade shade;
        Captions captions;
        pro::Pills mode, process;
        pro::RingKnob threshold;
        pro::Knob range, hp, lp;
        pro::ArcSlider link, lookahead;
        pro::GlowTag listen;
        std::unique_ptr<pb::smooth::FrameClock> clock;   // zuletzt: wird zuerst gelöscht
    };
}
