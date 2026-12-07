#include "DeEsserDsp.h"

namespace
{
    constexpr int subBlock = 32;                 // Filter-Koeffizienten werden alle 32 Samples nachgeführt
    constexpr double butter4Q1 = 0.54119610;     // Butterworth 4. Ordnung = zwei Biquads mit diesen Q
    constexpr double butter4Q2 = 1.30656296;
    constexpr double butter2Q = 0.70710678;      // Linkwitz-Riley 4 = zwei Butterworth 2. Ordnung
}

void DeEsserDsp::Biquad::set (bool highPass, double hz, double q, double sr) noexcept
{
    const double w0 = juce::MathConstants<double>::twoPi * hz / sr;
    const double cw = std::cos (w0), alpha = std::sin (w0) / (2.0 * q);
    const double a0 = 1.0 + alpha;
    if (highPass)
    {
        b0 = (1.0 + cw) * 0.5 / a0;
        b1 = -(1.0 + cw) / a0;
    }
    else
    {
        b0 = (1.0 - cw) * 0.5 / a0;
        b1 = (1.0 - cw) / a0;
    }
    b2 = b0;
    a1 = -2.0 * cw / a0;
    a2 = (1.0 - alpha) / a0;
}

float DeEsserDsp::detectionMagnitude (float hz, float hpHz, float lpHz) noexcept
{
    const double f = juce::jmax (1.0f, hz);
    const double hp = 1.0 / std::sqrt (1.0 + std::pow (hpHz / f, 8.0));
    const double lp = 1.0 / std::sqrt (1.0 + std::pow (f / lpHz, 4.0));
    return (float) (hp * lp);
}

void DeEsserDsp::limitBand (float& hp, float& lp, double sr) noexcept
{
    const float top = (float) (0.45 * sr);
    hp = juce::jlimit (500.0f, top / 1.2f, hp);
    lp = juce::jlimit (hp * 1.2f, top, lp);
}

void DeEsserDsp::prepare (double sr, int, int)
{
    sampleRate = sr;
    maxL = (int) std::ceil (maxLookaheadMs * 0.001 * sr);
    for (auto& c : ch)
    {
        c.delay.assign ((size_t) maxL + 1, 0.0f);
        c.bandDelay.assign ((size_t) maxL + 1, 0.0f);
    }

    hpSmooth.reset (sr, 0.05);
    lpSmooth.reset (sr, 0.05);
    for (auto* v : { &threshold, &range, &link, &splitMix, &listenMix })
        v->reset (sr, 0.02);

    bandRelease = dyn::coefficient (15.0, sr);
    fullRelease = dyn::coefficient (30.0, sr);
    reset();
}

void DeEsserDsp::reset()
{
    first = true;
    L = 0;
    delayPos = 0;
    lastReductionDb = 0.0f;
    for (auto& c : ch)
    {
        for (auto* b : { &c.detHp1, &c.detHp2, &c.detLp, &c.xLp1, &c.xLp2, &c.xHp1, &c.xHp2 })
            b->clear();
        c.bandEnv = c.fullEnv = c.gainDb = 0.0f;
        std::fill (c.delay.begin(), c.delay.end(), 0.0f);
        std::fill (c.bandDelay.begin(), c.bandDelay.end(), 0.0f);
        c.hold.prepare (1);
    }
}

void DeEsserDsp::applyLookahead (int newL)
{
    L = newL;
    delayPos = 0;
    for (auto& c : ch)
    {
        std::fill (c.delay.begin(), c.delay.end(), 0.0f);
        std::fill (c.bandDelay.begin(), c.bandDelay.end(), 0.0f);
        c.hold.prepare (L + 1);
    }
}

void DeEsserDsp::updateFilters (float hp, float lp) noexcept
{
    for (auto& c : ch)
    {
        c.detHp1.set (true, hp, butter4Q1, sampleRate);
        c.detHp2.set (true, hp, butter4Q2, sampleRate);
        c.detLp.set (false, lp, butter2Q, sampleRate);
        c.xLp1.set (false, hp, butter2Q, sampleRate);
        c.xLp2.set (false, hp, butter2Q, sampleRate);
        c.xHp1.set (true, hp, butter2Q, sampleRate);
        c.xHp2.set (true, hp, butter2Q, sampleRate);
    }
}

void DeEsserDsp::process (juce::AudioBuffer<float>& buffer, const Settings& s)
{
    const int n = buffer.getNumSamples();
    const int nc = juce::jmin (2, buffer.getNumChannels());
    if (n == 0 || nc == 0)
        return;

    float hp = s.hpHz, lp = s.lpHz;
    limitBand (hp, lp, sampleRate);

    if (first)
    {
        hpSmooth.setCurrentAndTargetValue (hp);
        lpSmooth.setCurrentAndTargetValue (lp);
        threshold.setCurrentAndTargetValue (s.thresholdDb);
        range.setCurrentAndTargetValue (s.rangeDb);
        link.setCurrentAndTargetValue (s.link);
        splitMix.setCurrentAndTargetValue (s.splitBand ? 1.0f : 0.0f);
        listenMix.setCurrentAndTargetValue (s.listen ? 1.0f : 0.0f);
        updateFilters (hp, lp);
        applyLookahead (lookaheadSamples (s.lookaheadMs));
        first = false;
    }

    const int newL = lookaheadSamples (s.lookaheadMs);
    if (newL != L)
        applyLookahead (newL);

    hpSmooth.setTargetValue (hp);
    lpSmooth.setTargetValue (lp);
    threshold.setTargetValue (s.thresholdDb);
    range.setTargetValue (juce::jmax (0.0f, s.rangeDb));
    link.setTargetValue (juce::jlimit (0.0f, 1.0f, s.link));
    splitMix.setTargetValue (s.splitBand ? 1.0f : 0.0f);
    listenMix.setTargetValue (s.listen ? 1.0f : 0.0f);

    const bool vocal = s.mode == Mode::singleVocal;
    const float ratio = vocal ? 20.0f : 4.0f;
    const float knee = vocal ? 3.0f : 10.0f;
    // Mit Lookahead: in rund L Samples ganz eingeblendet (Zeitkonstante L/4), ohne: kurzer fester Attack
    const float attack = L > 0 ? (float) std::exp (-4.0 / L) : dyn::coefficient (vocal ? 0.5 : 2.0, sampleRate);
    const float release = dyn::coefficient (vocal ? 60.0 : 120.0, sampleRate);
    const int size = maxL + 1;

    float* data[2] = { buffer.getWritePointer (0), buffer.getWritePointer (nc > 1 ? 1 : 0) };
    float inPeak = 0.0f, keyPeakDb = -180.0f, redPeak = 0.0f;

    for (int pos = 0; pos < n; pos += subBlock)
    {
        const int len = juce::jmin (subBlock, n - pos);
        if (hpSmooth.isSmoothing() || lpSmooth.isSmoothing())
            updateFilters (hpSmooth.skip (len), lpSmooth.skip (len));

        for (int i = pos; i < pos + len; ++i)
        {
            const float thr = threshold.getNextValue();
            const float rng = range.getNextValue();
            const float lk = link.getNextValue();
            const float sm = splitMix.getNextValue();
            const float lm = listenMix.getNextValue();
            const int readPos = (delayPos - L + size) % size;

            float key[2] = { -180.0f, -180.0f }, band[2] = { 0.0f, 0.0f };
            for (int c = 0; c < nc; ++c)
            {
                auto& st = ch[(size_t) c];
                const float x = data[c][i];
                inPeak = juce::jmax (inPeak, std::abs (x));
                band[c] = st.detLp.process (st.detHp2.process (st.detHp1.process (x)));
                st.bandEnv = juce::jmax (std::abs (band[c]), st.bandEnv * bandRelease);
                st.fullEnv = juce::jmax (std::abs (x), st.fullEnv * fullRelease);
                const float bandDb = dyn::toDb (st.bandEnv);
                key[c] = vocal ? bandDb + 0.5f * (bandDb - dyn::toDb (st.fullEnv)) : bandDb;
            }

            const float maxKey = nc > 1 ? juce::jmax (key[0], key[1]) : key[0];
            keyPeakDb = juce::jmax (keyPeakDb, maxKey);
            float reduction = 0.0f;

            for (int c = 0; c < nc; ++c)
            {
                auto& st = ch[(size_t) c];
                const float k = key[c] + lk * (maxKey - key[c]);
                float r = juce::jmin (rng, dyn::compressDb (k, thr, ratio, knee));
                if (L > 0)
                    r = st.hold.push (r);
                st.gainDb = r + (r > st.gainDb ? attack : release) * (st.gainDb - r);
                reduction = juce::jmax (reduction, st.gainDb);
                const float g = dyn::fromDb (-st.gainDb);

                st.delay[(size_t) delayPos] = data[c][i];
                st.bandDelay[(size_t) delayPos] = band[c];
                const float xd = st.delay[(size_t) readPos];
                const float bd = st.bandDelay[(size_t) readPos];

                const float wide = xd * g;
                const float lo = st.xLp2.process (st.xLp1.process (xd));
                const float hi = st.xHp2.process (st.xHp1.process (xd));
                float y = wide + sm * (lo + g * hi - wide);
                y += lm * (bd - y);
                data[c][i] = y;
            }

            redPeak = juce::jmax (redPeak, reduction);
            lastReductionDb = reduction;
            delayPos = (delayPos + 1) % size;
        }
    }

    // Mono-Puffer mit einem Kanal: nichts weiter. Mehr als 2 Kanäle gibt es im Rahmen nicht.
    dyn::Meter::raise (meter.input, inPeak);
    dyn::Meter::raise (meter.key, dyn::fromDb (keyPeakDb));
    dyn::Meter::raise (meter.reduction, redPeak);
}
