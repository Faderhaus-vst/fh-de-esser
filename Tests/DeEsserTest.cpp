// Messprogramm für FH De-Esser - läuft im Release-CI, Release nur wenn alles grün ist.
#include "DeEsserDsp.h"
#include "PbTest.h"
#include <memory>

using namespace pbtest;
using Mode = DeEsserDsp::Mode;

namespace
{
    std::unique_ptr<DeEsserDsp> make (double sr, int channels = 2)
    {
        auto d = std::make_unique<DeEsserDsp>();
        d->prepare (sr, 512, channels);
        return d;
    }

    /** In Blöcken wechselnder Größe verarbeiten (wie im Host). */
    void run (DeEsserDsp& d, Buffer& x, const DeEsserDsp::Settings& s)
    {
        const int sizes[] = { 512, 37, 1024, 256, 1, 480 };
        int start = 0, k = 0;
        while (start < x.getNumSamples())
        {
            const int len = juce::jmin (sizes[k++ % 6], x.getNumSamples() - start);
            juce::AudioBuffer<float> view (x.getArrayOfWritePointers(), x.getNumChannels(), start, len);
            d.process (view, s);
            start += len;
        }
    }

    Buffer sum (const Buffer& a, const Buffer& b)
    {
        Buffer r (a);
        for (int c = 0; c < r.getNumChannels(); ++c)
            r.addFrom (c, 0, b, c, 0, r.getNumSamples());
        return r;
    }

    const char* modeName (Mode m) { return m == Mode::singleVocal ? "Single Vocal" : "Allround"; }

    /** Pegeländerung im eingeschwungenen Teil (letzte 0,4 s) in dB. */
    float changeDb (const Buffer& in, const Buffer& out, int channel = 0)
    {
        const int start = in.getNumSamples() - juce::jmin ((int) (0.4 * 48000.0), in.getNumSamples() / 2);
        return rmsDb (out, start, -1, channel) - rmsDb (in, start, -1, channel);
    }
}

int main()
{
    Report r ("FH De-Esser");
    constexpr double sr = 48000.0;

    // 1. Zischlaute (6-9 kHz) werden um Range abgesenkt - ganzes Signal, beide Modi, mehrere Raten
    {
        float worst = 0.0f;
        int cases = 0;
        for (double rate : { 44100.0, 48000.0, 96000.0 })
            for (Mode m : { Mode::singleVocal, Mode::allround })
                for (float range : { 3.0f, 6.0f, 12.0f, 24.0f })
                    for (double hz : { 6000.0, 7500.0, 9000.0 })
                    {
                        auto d = make (rate);
                        DeEsserDsp::Settings s;
                        s.mode = m;
                        s.thresholdDb = -40.0f;
                        s.rangeDb = range;
                        auto in = sine (hz, 1.5, rate, 0.5f);
                        auto out = in;
                        run (*d, out, s);
                        const int start = (int) (rate * 1.0);
                        const float change = rmsDb (out, start) - rmsDb (in, start);
                        worst = juce::jmax (worst, std::abs (change + range));
                        ++cases;
                    }
        r.check (worst <= 0.1f, "Zischlaut 6/7,5/9 kHz, -6 dBFS, Threshold -40: Absenkung = Range (3/6/12/24 dB), "
                                "beide Modi, 44,1/48/96 kHz (" + juce::String (cases) + " Fälle), größte Abweichung "
                                    + fmt (worst, 3) + " dB");
    }

    // 2. Tiefe und Mitten lösen nichts aus und bleiben bitgenau (ganzes Signal)
    for (Mode m : { Mode::singleVocal, Mode::allround })
    {
        float worstDiff = 0.0f;
        juce::String detail;
        for (double hz : { 60.0, 200.0, 500.0, 1000.0, 2000.0 })
        {
            auto d = make (sr);
            DeEsserDsp::Settings s;
            s.mode = m;
            s.thresholdDb = -40.0f;
            s.rangeDb = 24.0f;
            auto in = sine (hz, 1.0, sr, 0.9f);
            const int fade = (int) (0.01 * sr);   // 10 ms Einblenden: ein harter Einsatz ist selbst breitbandig
            for (int c = 0; c < in.getNumChannels(); ++c)
                in.applyGainRamp (c, 0, fade, 0.0f, 1.0f);
            auto out = in;
            run (*d, out, s);
            float diff = 0.0f;
            for (int i = 0; i < in.getNumSamples(); ++i)
                diff = juce::jmax (diff, std::abs (out.getSample (0, i) - in.getSample (0, i)));
            worstDiff = juce::jmax (worstDiff, diff);
            detail << " " << juce::String ((int) hz) << ":" << juce::String (diff, 6);
        }
        // Allround misst absolut: 2 kHz bei -1 dBFS liegt nach der Hochpass-Flanke (5 kHz, 4. Ordnung) bei rund -33 dB
        // und damit über Threshold -40 - das ist gewollt und wird unten getrennt geprüft.
        float upTo1k = 0.0f;
        for (auto token : juce::StringArray::fromTokens (detail.trim(), " ", ""))
            if (token.upToFirstOccurrenceOf (":", false, false).getIntValue() <= 1000)
                upTo1k = juce::jmax (upTo1k, token.fromFirstOccurrenceOf (":", false, false).getFloatValue());
        const bool pass = m == Mode::singleVocal ? worstDiff == 0.0f : upTo1k == 0.0f;
        r.check (pass, juce::String (modeName (m)) + (m == Mode::singleVocal ? ": 60-2000 Hz" : ": 60-1000 Hz")
                           + " bei -1 dBFS, Threshold -40, Range 24: Ausgang bitgenau = Eingang (Abweichung je Frequenz" + detail + ")");
    }

    // 2b. Allround, 2 kHz bei -1 dBFS: löst erst unterhalb des Restpegels nach der Filterflanke aus (ca. -33 dB)
    {
        float red[2];
        for (int k = 0; k < 2; ++k)
        {
            auto d = make (sr);
            DeEsserDsp::Settings s;
            s.mode = Mode::allround;
            s.thresholdDb = k == 0 ? -25.0f : -40.0f;   // -25: Pegel liegt auch unter dem weichen Knie (10 dB)
            s.rangeDb = 24.0f;
            auto x = sine (2000.0, 1.0, sr, 0.9f);
            for (int c = 0; c < x.getNumChannels(); ++c)
                x.applyGainRamp (c, 0, (int) (0.01 * sr), 0.0f, 1.0f);
            run (*d, x, s);
            red[k] = d->getReductionDb();
        }
        r.check (red[0] == 0.0f && red[1] > 0.0f, "Allround, 2 kHz bei -1 dBFS: Threshold -25 senkt " + fmt (red[0], 2)
                                                     + " dB ab, Threshold -40 senkt " + fmt (red[1], 2) + " dB ab (Rest nach der Hochpass-Flanke)");
    }

    // 3. Nur Zischband: Tiefe/Mitten im selben Signal bleiben, das Zischband wird abgesenkt
    for (Mode m : { Mode::singleVocal, Mode::allround })
    {
        float worstLow = 0.0f, worstHigh = 0.0f;
        juce::String detail;
        for (double low : { 200.0, 1000.0 })
            for (double high : { 6000.0, 7500.0, 9000.0 })
            {
                auto d = make (sr);
                DeEsserDsp::Settings s;
                s.mode = m;
                s.splitBand = true;
                s.hpHz = 3000.0f;
                s.thresholdDb = -40.0f;
                s.rangeDb = 6.0f;
                auto in = sum (sine (low, 1.5, sr, 0.4f), sine (high, 1.5, sr, 0.4f));
                auto out = in;
                run (*d, out, s);
                const int start = (int) sr, len = (int) (0.5 * sr);
                const float lowChange = toDb (magnitudeAt (out, low, sr, 0, start, len)) - toDb (magnitudeAt (in, low, sr, 0, start, len));
                const float highChange = toDb (magnitudeAt (out, high, sr, 0, start, len)) - toDb (magnitudeAt (in, high, sr, 0, start, len));
                worstLow = juce::jmax (worstLow, std::abs (lowChange));
                worstHigh = juce::jmax (worstHigh, std::abs (highChange + 6.0f));
            }
        r.check (worstLow <= 0.1f && worstHigh <= 0.6f,
                 juce::String (modeName (m)) + ", Nur Zischband (Weiche 3 kHz): 200/1000 Hz bleiben (max. "
                     + fmt (worstLow, 3) + " dB), 6/7,5/9 kHz um Range 6 dB abgesenkt (max. Abweichung " + fmt (worstHigh, 2)
                     + " dB - Flanke der Weiche)");
    }

    // 4. Unter der Schwelle und bei Range 0: bitgenau
    {
        auto d = make (sr);
        DeEsserDsp::Settings s;
        s.thresholdDb = -20.0f;
        auto in = sine (7500.0, 1.0, sr, 0.03f);   // -30 dBFS
        auto out = in;
        run (*d, out, s);
        bool same = true;
        for (int i = 0; i < in.getNumSamples(); ++i)
            same = same && out.getSample (0, i) == in.getSample (0, i);
        r.check (same, "Zischlaut -30 dBFS unter Threshold -20: bitgenau unverändert");

        auto d2 = make (sr);
        s.thresholdDb = -60.0f;
        s.rangeDb = 0.0f;
        auto in2 = sine (7500.0, 1.0, sr, 0.5f);
        auto out2 = in2;
        run (*d2, out2, s);
        same = true;
        for (int i = 0; i < in2.getNumSamples(); ++i)
            same = same && out2.getSample (0, i) == in2.getSample (0, i);
        r.check (same, "Range 0: bitgenau unverändert");
    }

    // 5. Single Vocal unterscheidet: Vokal mit etwas Höhen löst nicht aus, Allround (absolut) schon
    {
        float red[2];
        for (Mode m : { Mode::singleVocal, Mode::allround })
        {
            auto d = make (sr);
            DeEsserDsp::Settings s;
            s.mode = m;
            s.thresholdDb = -35.0f;
            s.rangeDb = 6.0f;
            auto x = sum (sine (1000.0, 1.0, sr, 0.5f), sine (7500.0, 1.0, sr, 0.05f));   // Höhen 20 dB unter dem Grundton
            run (*d, x, s);
            red[(int) m] = d->getReductionDb();
        }
        r.check (red[0] < 0.1f && red[1] > 5.9f, "Vokal (1 kHz -6 dBFS + 7,5 kHz -26 dBFS), Threshold -35: Single Vocal senkt "
                                                     + fmt (red[0], 2) + " dB ab (relativ: kein Zischlaut), Allround "
                                                     + fmt (red[1], 2) + " dB (absolut über der Schwelle)");
    }

    // 6. Latenz: 0 ohne Lookahead, sonst = Lookahead, gemessen = gemeldet
    for (float lookMs : { 0.0f, 0.5f, 2.0f, 10.0f })
    {
        auto d = make (sr);
        DeEsserDsp::Settings s;
        s.lookaheadMs = lookMs;
        auto x = impulse (2048, 100);
        x.applyGain (0.001f);   // weit unter der Schwelle
        d->process (x, s);
        const int expected = (int) std::lround (lookMs * 0.001 * sr);
        const int got = indexOfPeak (x) - 100;
        r.check (got == expected && d->getLatencySamples() == expected && d->latencyFor (lookMs) == expected
                     && near (x.getSample (0, 100 + expected), 0.001f, 1.0e-9f),
                 "Lookahead " + fmt (lookMs, 1) + " ms: Latenz " + juce::String (got) + " Samples gemessen = gemeldet ("
                     + juce::String (expected) + ")");
    }

    // 7. Lookahead fängt den Anfang: Zischlaut setzt plötzlich ein
    {
        float firstMs[2];
        for (int k = 0; k < 2; ++k)
        {
            const float lookMs = k == 0 ? 0.0f : 5.0f;
            auto d = make (sr);
            DeEsserDsp::Settings s;
            s.thresholdDb = -40.0f;
            s.rangeDb = 12.0f;
            s.lookaheadMs = lookMs;
            auto x = silence (0.5, sr);
            const int onset = (int) (0.2 * sr);
            for (int i = onset; i < x.getNumSamples(); ++i)
                for (int c = 0; c < 2; ++c)
                    x.setSample (c, i, 0.5f * (float) std::sin (juce::MathConstants<double>::twoPi * 7500.0 * (i - onset) / sr));
            run (*d, x, s);
            const int arrive = onset + d->getLatencySamples();
            firstMs[k] = peakDb (x, arrive, (int) (0.001 * sr));   // Spitze in der ersten Millisekunde
        }
        r.check (firstMs[1] <= -6.0f - 12.0f + 0.5f && firstMs[0] > firstMs[1] + 3.0f,
                 "Einsatz eines Zischlauts (-6 dBFS, Range 12): erste ms mit Lookahead 5 ms " + fmt (firstMs[1], 1)
                     + " dBFS (schon abgesenkt), ohne " + fmt (firstMs[0], 1) + " dBFS");
    }

    // 8. Sidechain abhören: man hört nur das Erkennungsband
    {
        float lowDb = 0.0f, highDb = 0.0f;
        for (int k = 0; k < 2; ++k)
        {
            auto d = make (sr);
            DeEsserDsp::Settings s;
            s.listen = true;
            s.thresholdDb = 0.0f;
            auto in = sine (k == 0 ? 200.0 : 7500.0, 1.0, sr, 0.5f);
            auto out = in;
            run (*d, out, s);
            (k == 0 ? lowDb : highDb) = changeDb (in, out);
        }
        r.check (lowDb < -60.0f && std::abs (highDb) < 1.0f,
                 "Abhören (Band 5-14 kHz): 200 Hz " + fmt (lowDb, 1) + " dB, 7,5 kHz " + fmt (highDb, 2) + " dB");
    }

    // 9. Stereo-Link: links Zischlaut, rechts Tiefe
    {
        float right[2];
        for (int k = 0; k < 2; ++k)
        {
            auto d = make (sr);
            DeEsserDsp::Settings s;
            s.thresholdDb = -40.0f;
            s.rangeDb = 6.0f;
            s.link = k == 0 ? 0.0f : 1.0f;
            auto in = sine (7500.0, 1.0, sr, 0.5f);
            auto low = sine (200.0, 1.0, sr, 0.5f);
            in.copyFrom (1, 0, low, 1, 0, low.getNumSamples());
            auto out = in;
            run (*d, out, s);
            right[k] = changeDb (in, out, 1);
        }
        r.check (std::abs (right[0]) < 0.01f && std::abs (right[1] + 6.0f) < 0.1f,
                 "Stereo-Link: rechter Kanal (200 Hz) bei Link 0 % " + fmt (right[0], 2) + " dB, bei 100 % " + fmt (right[1], 2)
                     + " dB (folgt dem linken Zischlaut)");
    }

    // 10. Stille bleibt still - alle Betriebsarten, auch nach lautem Signal
    {
        float worst = 0.0f;
        for (int variant = 0; variant < 4; ++variant)
        {
            auto d = make (sr);
            DeEsserDsp::Settings s;
            s.splitBand = variant & 1;
            s.listen = variant == 2;
            s.lookaheadMs = variant == 3 ? 5.0f : 0.0f;
            auto x = silence (0.5, sr);
            run (*d, x, s);
            worst = juce::jmax (worst, peak (x));
            auto loud = noise (0.5, sr, 1.0f);
            run (*d, loud, s);
            auto after = silence (1.0, sr);
            run (*d, after, s);
            worst = juce::jmax (worst, peak (after, (int) (0.5 * sr)));
        }
        r.check (worst < 1.0e-6f, "Stille bleibt still (ganzes Signal, Band, Abhören, Lookahead; auch nach Rauschen): Spitze "
                                      + fmt (toDb (worst), 1) + " dBFS");
    }

    // 11. Keine NaN/Inf: lautes Rauschen, extreme Einstellungen, Parameter springen jeden Block, Mono
    {
        bool ok = true;
        juce::Random rng (11);
        for (int channels : { 1, 2 })
        {
            auto d = make (sr, channels);
            auto x = noise (2.0, sr, 4.0f, channels, 5);
            int start = 0;
            while (start < x.getNumSamples())
            {
                DeEsserDsp::Settings s;
                s.mode = rng.nextBool() ? Mode::allround : Mode::singleVocal;
                s.thresholdDb = -60.0f + 60.0f * rng.nextFloat();
                s.rangeDb = 24.0f * rng.nextFloat();
                s.splitBand = rng.nextBool();
                s.hpHz = 2000.0f + 14000.0f * rng.nextFloat();
                s.lpHz = 3000.0f + 17000.0f * rng.nextFloat();
                s.listen = rng.nextInt (8) == 0;
                s.link = rng.nextFloat();
                s.lookaheadMs = rng.nextInt (4) == 0 ? 10.0f * rng.nextFloat() : 0.0f;
                const int len = juce::jmin (1 + rng.nextInt (700), x.getNumSamples() - start);
                juce::AudioBuffer<float> view (x.getArrayOfWritePointers(), channels, start, len);
                d->process (view, s);
                start += len;
            }
            ok = ok && allFinite (x);
        }
        r.check (ok, "Rauschen +12 dBFS, zufällige Einstellungen je Block, Mono und Stereo: keine ungültigen Werte");
    }

    // 12. Erkennungsfilter verschieben während Zischlaut: keine Sprünge
    {
        auto d = make (sr);
        DeEsserDsp::Settings s;
        s.thresholdDb = -40.0f;
        s.rangeDb = 12.0f;
        s.splitBand = true;
        auto x = sine (7500.0, 2.0, sr, 0.5f);
        const float inStep = maxStep (x);
        int start = 0, k = 0;
        while (start < x.getNumSamples())
        {
            s.hpHz = 2000.0f * std::pow (4.0f, std::sin ((float) k++ * 0.05f) * 0.5f + 0.5f);   // 2-8 kHz hin und her
            const int len = juce::jmin (256, x.getNumSamples() - start);
            juce::AudioBuffer<float> view (x.getArrayOfWritePointers(), 2, start, len);
            d->process (view, s);
            start += len;
        }
        const float outStep = maxStep (x);
        r.check (allFinite (x) && outStep <= inStep * 1.05f,
                 "High-Pass 2-8 kHz bewegt (Nur Band): größter Sample-Sprung " + fmt (outStep, 3) + " (Eingang " + fmt (inStep, 3) + ")");
    }

    return r.finish();
}
