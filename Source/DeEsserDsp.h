#pragma once

#include "DynCore.h"
#include <array>

/**
    DSP von FH De-Esser - ohne JUCE-Processor, damit der Test ihn direkt messen kann.

    Erkennung (Sidechain, je Kanal):
      band = Hochpass 4. Ordnung (Butterworth) bei hpHz, dann Tiefpass 2. Ordnung bei lpHz
      Pegel = Spitzenwert-Hüllkurve (sofort hoch, kurz zurück) von band und vom ganzen Signal
      Single Vocal: key = Band + 0,5 * (Band - Gesamt)  -> Vokale mit etwas Höhenanteil lösen kaum aus,
                    nur Laute, in denen das Zischband dominiert; schnelle Zeiten, harte Kennlinie
      Allround:     key = Band (absolut) -> für Gruppen/Mischungen; weichere Kennlinie, längere Zeiten
      Stereo-Link:  key je Kanal wird um 'link' Richtung des lautesten Kanals gezogen (in dB)

    Absenkung r = Kennlinie (key über Threshold), höchstens Range, geglättet mit Attack/Release.
    Lookahead > 0: das Audiosignal wird um L Samples verzögert, r über L+1 Samples gehalten (gleitendes Maximum)
    und mit kurzem Attack eingeblendet - die Absenkung liegt schon an, wenn der Zischlaut ankommt. Latenz = L.

    Wirkung:
      Ganzes Signal: y = x * g
      Nur Band:      Linkwitz-Riley-Weiche 4. Ordnung bei hpHz: y = tief + g * hoch
                     (tief und hoch sind phasengleich, Summe = Allpass: bei g = 1 flacher Betrag)
      Abhören:       y = Erkennungsband (was der De-Esser hört), verzögert wie das Audio
*/
class DeEsserDsp
{
public:
    enum class Mode { singleVocal = 0, allround = 1 };

    struct Settings
    {
        Mode mode = Mode::singleVocal;
        float thresholdDb = -30.0f;
        float rangeDb = 6.0f;
        bool splitBand = false;     // false = ganzes Signal, true = nur das Band über hpHz
        float hpHz = 5000.0f;
        float lpHz = 14000.0f;
        bool listen = false;        // Sidechain abhören
        float link = 1.0f;          // Stereo-Link 0..1
        float lookaheadMs = 0.0f;   // 0 = aus (Latenz 0)
    };

    /** Werte für die Anzeige, vom Audio-Thread geschrieben (Maximum seit dem letzten Abholen). */
    struct Meter
    {
        std::atomic<float> input { 0.0f }, key { 0.0f }, reduction { 0.0f };   // key als Faktor (linear)
    };

    static constexpr double maxLookaheadMs = 10.0;

    void prepare (double sampleRate, int maxBlockSize, int numChannels);
    void reset();
    void process (juce::AudioBuffer<float>&, const Settings&);

    int latencyFor (double lookaheadMs) const noexcept { return lookaheadSamples (lookaheadMs); }
    int getLatencySamples() const noexcept             { return L; }

    float getReductionDb() const noexcept { return lastReductionDb; }   // für Tests: aktuelle Absenkung (lautester Kanal)
    Meter meter;

    /** Betrag des Erkennungsfilters (analog gerechnet) - für die Anzeige. */
    static float detectionMagnitude (float hz, float hpHz, float lpHz) noexcept;

    /** Tatsächlich verwendete Grenzen (LP mindestens 20 % über HP, beide unter Nyquist). */
    static void limitBand (float& hp, float& lp, double sampleRate) noexcept;

private:
    struct Biquad
    {
        double b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0;
        double s1 = 0, s2 = 0;

        float process (float x) noexcept
        {
            const double y = b0 * x + s1;
            s1 = b1 * x - a1 * y + s2;
            s2 = b2 * x - a2 * y;
            return (float) y;
        }

        void clear() noexcept { s1 = s2 = 0; }
        void set (bool highPass, double hz, double q, double sr) noexcept;
    };

    struct Channel
    {
        Biquad detHp1, detHp2, detLp;            // Erkennung
        Biquad xLp1, xLp2, xHp1, xHp2;           // Weiche (auf dem verzögerten Signal)
        float bandEnv = 0.0f, fullEnv = 0.0f;
        float gainDb = 0.0f;                     // geglättete Absenkung (>= 0)
        dyn::SlidingMax hold;
        std::vector<float> delay, bandDelay;
    };

    int lookaheadSamples (double ms) const noexcept
    {
        return juce::jlimit (0, maxL, (int) std::lround (juce::jmax (0.0, ms) * 0.001 * sampleRate));
    }

    void updateFilters (float hp, float lp) noexcept;
    void applyLookahead (int newL);

    double sampleRate = 44100.0;
    int maxL = 0, L = 0, delayPos = 0;
    bool first = true;
    std::array<Channel, 2> ch;

    juce::SmoothedValue<float, juce::ValueSmoothingTypes::Multiplicative> hpSmooth { 5000.0f }, lpSmooth { 14000.0f };
    juce::SmoothedValue<float> threshold { -30.0f }, range { 6.0f }, link { 1.0f }, splitMix { 0.0f }, listenMix { 0.0f };
    float bandRelease = 0.0f, fullRelease = 0.0f;
    float lastReductionDb = 0.0f;
};
