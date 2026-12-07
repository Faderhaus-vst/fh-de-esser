#include "PbPlugin.h"
#include "DeEsserDsp.h"
#include "ProEditor.h"
#include "DynDemo.h"

using namespace juce;

namespace
{
    deesserui::Frame takeFrame (DeEsserDsp::Meter& m)
    {
        deesserui::Frame f;
        f.inDb = dyn::toDb (m.input.exchange (0.0f));
        f.keyDb = dyn::toDb (m.key.exchange (0.0f));
        f.grDb = m.reduction.exchange (0.0f);
        return f;
    }

    /** Editor-Bild: Stimme (Vokal mit Obertönen) mit Zischlauten dazwischen, durch den echten DSP. Das Balken-Spektrum
        bekommt den Eingang mitten in einem Zischlaut (bei 5,74 s). */
    std::vector<deesserui::Frame> demoFrames (const DeEsserDsp::Settings& s, deesserui::SpectrumTap& tap)
    {
        constexpr double sr = 48000.0;
        DeEsserDsp dsp;
        dsp.prepare (sr, 1600, 2);
        Random rng (3);
        const int hop = (int) (sr / 30.0);
        AudioBuffer<float> block (2, hop);
        std::vector<deesserui::Frame> frames;
        tap.sampleRate = sr;
        double hpState = 0.0, prev = 0.0;
        for (int start = 0; start < (int) (sr * 6.0); start += hop)
        {
            for (int i = 0; i < hop; ++i)
            {
                const double t = (start + i) / sr;
                const double word = std::fmod (t, 0.75);
                const double vowel = word < 0.45 ? std::sin (MathConstants<double>::pi * word / 0.45) : 0.0;
                double x = 0.0;
                for (int h = 1; h <= 8; ++h)
                    x += 0.25 / h * std::sin (MathConstants<double>::twoPi * 180.0 * h * t);
                x *= vowel * (0.6 + 0.4 * std::sin (MathConstants<double>::twoPi * t / 2.5));
                // Zischlaut: Hochpass-Rauschen zwischen den Silben
                const double noise = rng.nextFloat() * 2.0 - 1.0;
                hpState = 0.6 * (hpState + noise - prev);
                prev = noise;
                const double s1 = word > 0.47 && word < 0.66 ? std::sin (MathConstants<double>::pi * (word - 0.47) / 0.19) : 0.0;
                x += 0.7 * s1 * hpState;
                block.setSample (0, i, (float) x);
                block.setSample (1, i, (float) x);
            }
            if (start <= (int) (sr * 5.74) && start + hop > (int) (sr * 5.74) - deesserui::SpectrumTap::fftSize)
                tap.push (block);
            dsp.process (block, s);
            frames.push_back (takeFrame (dsp.meter));
        }
        return frames;
    }
}

/** FH De-Esser: Zischlaute erkennen (Band zwischen High-Pass und Low-Pass) und um höchstens Range absenken. */
class DeEsserProcessor : public pb::Processor
{
public:
    DeEsserProcessor() : pb::Processor (createLayout()) {}

    static pb::Layout createLayout()
    {
        pb::Layout layout;
        layout.add (pb::choiceParam ("mode", "param.mode", { "Vocal", "Allround" }, 0));   // Vocal = eine Stimme
        layout.add (pb::dbParam ("threshold", "param.threshold", -60.0f, 0.0f, -30.0f));
        layout.add (pb::dbParam ("range", "param.range", 0.0f, 24.0f, 6.0f));
        layout.add (pb::choiceParam ("band", "param.band", { "choice.band.whole", "choice.band.band" }, 0));
        layout.add (pb::hzParam ("hp", "param.hp", 2000.0f, 16000.0f, 5000.0f));
        layout.add (pb::hzParam ("lp", "param.lp", 3000.0f, 20000.0f, 14000.0f));
        layout.add (pb::percentParam ("link", "param.link", 1.0f));
        layout.add (pb::floatParam ("lookahead", "param.lookahead", 0.0f, 10.0f, 0.0f, "ms", 2.0f, 1));
        layout.add (pb::boolParam ("listen", "param.listen", false));
        return layout;
    }

    StringArray getEditorParameters() const override { return {}; }   // eigener Editor (createEditor)

    // Akzent der Profi-Linie (palette.json): FH De-Esser
    Colour getPluginColour() const override { return pb::pro::accentFor ("De-Esser").dark; }

    // Werks-Presets: je Kategorie von sanft bis extrem. Nur Abweichungen vom Standard
    // (Vocal, Threshold -30, Range 6, Ganz, HP 5 kHz, LP 14 kHz, Link 100 %, Lookahead 0).
    // Frauenstimmen zischen höher als Männerstimmen; Wirkung "Band" senkt nur den Zischbereich ab.
    std::vector<pb::Preset> getFactoryPresets() const override
    {
        return {
            { "Gesang", "Frauenstimme sanft",       { { "threshold", -26 }, { "range", 4 },  { "hp", 6500 }, { "lookahead", 2 } } },
            { "Gesang", "Frauenstimme",             { { "threshold", -32 }, { "range", 6 },  { "hp", 6500 }, { "lookahead", 2 }, { "band", 1 } } },
            { "Gesang", "Männerstimme sanft",       { { "threshold", -26 }, { "range", 4 },  { "hp", 4500 }, { "lookahead", 2 } } },
            { "Gesang", "Männerstimme",             { { "threshold", -32 }, { "range", 6 },  { "hp", 4500 }, { "lookahead", 2 }, { "band", 1 } } },
            { "Gesang", "Rap nach vorn",            { { "threshold", -36 }, { "range", 9 },  { "hp", 5000 }, { "lookahead", 1 }, { "band", 1 } } },
            { "Gesang", "Scharfes Mikro hart",      { { "threshold", -42 }, { "range", 14 }, { "hp", 7000 }, { "lp", 12000 }, { "lookahead", 3 }, { "band", 1 } } },

            { "Instrumente", "Becken glätten",      { { "mode", 1 }, { "threshold", -30 }, { "range", 5 }, { "hp", 8000 }, { "lookahead", 3 }, { "band", 1 } } },
            { "Instrumente", "Gitarrensaiten quietschen", { { "mode", 1 }, { "threshold", -36 }, { "range", 6 }, { "hp", 2500 }, { "lp", 6000 }, { "band", 1 } } },

            { "Bus", "Mix-Zischen leicht",          { { "mode", 1 }, { "threshold", -24 }, { "range", 3 }, { "hp", 7000 }, { "lookahead", 5 }, { "band", 1 } } },
            { "Bus", "Master Höhen zähmen",         { { "mode", 1 }, { "threshold", -20 }, { "range", 2 }, { "hp", 9000 }, { "lookahead", 5 }, { "band", 1 } } },
        };
    }

    // Editor der FH Profi-Linie (Source/ProEditor.h). Editor-Bild ohne Host (PB_DEMO): echter DSP-Lauf als Verlauf.
    AudioProcessorEditor* createEditor() override
    {
        std::vector<deesserui::Frame> demo;
        if (dyn::demoRequested())
            demo = demoFrames (settings(), tap);
        return new deesserui::Editor (*this, [this] { return takeFrame (dsp.meter); }, tap, demo);
    }

    void prepareDsp (double newSampleRate, int maxBlockSize, int numChannels) override
    {
        dsp.prepare (newSampleRate, maxBlockSize, numChannels);
        tap.sampleRate = newSampleRate;
        setDspLatency (dsp.latencyFor (param ("lookahead")));
    }

    void resetDsp() override { dsp.reset(); }

    void processDsp (AudioBuffer<float>& buffer) override
    {
        tap.push (buffer);   // Eingang für das Balken-Spektrum der Anzeige
        dsp.process (buffer, settings());
        setDspLatency (dsp.getLatencySamples());
    }

private:
    DeEsserDsp::Settings settings() const
    {
        DeEsserDsp::Settings s;
        s.mode = param ("mode") >= 0.5f ? DeEsserDsp::Mode::allround : DeEsserDsp::Mode::singleVocal;
        s.thresholdDb = param ("threshold");
        s.rangeDb = param ("range");
        s.splitBand = param ("band") >= 0.5f;
        s.hpHz = param ("hp");
        s.lpHz = param ("lp");
        s.link = param ("link");
        s.lookaheadMs = param ("lookahead");
        s.listen = param ("listen") >= 0.5f;
        return s;
    }

    DeEsserDsp dsp;
    deesserui::SpectrumTap tap;
};

AudioProcessor* JUCE_CALLTYPE createPluginFilter() { return new DeEsserProcessor(); }
