//------------------------------------------------------------------------------
// gf_react.h - What the editors' audio-reactive art listens to: the output in three bands
// (low < 250 Hz, mid, high > 2.5 kHz), read from the scope's samples on the UI timer.
//
// Each band is scaled to its own recent peak, but that peak never drops below a share of the
// whole signal's: a band carrying little of the sound stays dim (a bass patch doesn't light the
// treble), one carrying a lot reads high. `punch` is how far the low end jumps above its own
// slow average (kicks, note onsets). Silence: everything 0.
//------------------------------------------------------------------------------
#pragma once

#include <algorithm>
#include <cmath>

#include "gf_plugin.h"

namespace gf {

struct AudioReact {
    enum { kLow, kMid, kHigh, kBands };
    double band[kBands] {}; // 0..1
    double level = 0;       // 0..1, the whole signal (dB-ish)
    double punch = 0;       // 0..1

    void update(const SynthPlugin& plug)
    {
        constexpr int kN = 1024, kWarm = 256; // ~21 ms at 48 kHz (the timer: 33 ms)
        static float l[kN], r[kN];
        plug.scopeRead(l, r, kN);
        double sr = std::max(8000u, plug.sampleRate());
        double a1 = 1 - std::exp(-2 * M_PI * 250 / sr), a2 = 1 - std::exp(-2 * M_PI * 2500 / sr);
        double lp1 = 0, lp2 = 0, sum[kBands] {}, total = 0;
        for (int i = 0; i < kN; i++) {
            double x = 0.5 * (l[i] + r[i]);
            lp1 += a1 * (x - lp1);
            lp2 += a2 * (x - lp2);
            if (i < kWarm) continue; // the filters settle
            double b[kBands] = {lp1, lp2 - lp1, x - lp2};
            for (int k = 0; k < kBands; k++) sum[k] += b[k] * b[k];
            total += x * x;
        }
        const double n = kN - kWarm;
        double rmsAll = std::sqrt(total / n);
        peakAll = std::max({rmsAll, peakAll * 0.995, 1e-4}); // ~6 s to halve
        static const double share[kBands] = {0.35, 0.3, 0.12}; // treble is naturally quieter
        for (int k = 0; k < kBands; k++) {
            double rms = std::sqrt(sum[k] / n);
            env[k] += (rms - env[k]) * (rms > env[k] ? 0.7 : 0.3);
            peak[k] = std::max({env[k], peak[k] * 0.993, share[k] * peakAll, 1e-5});
            band[k] = std::clamp(env[k] / peak[k], 0.0, 1.0);
        }
        // a gate: below about -60 dBFS the art rests
        double db = rmsAll > 1e-7 ? 20 * std::log10(rmsAll) : -140;
        double target = std::clamp((db + 60) / 54, 0.0, 1.0);
        level += (target - level) * (target > level ? 0.6 : 0.25);
        for (double& b : band) b *= std::min(1.0, level * 3);
        slowLow += (env[kLow] - slowLow) * 0.06;
        punch = std::clamp((env[kLow] - slowLow * 1.15) / std::max(slowLow, 1e-4), 0.0, 1.0) * std::min(1.0, level * 3);
    }

    bool quiet() const { return level < 0.02; }

private:
    double env[kBands] {}, peak[kBands] {}, peakAll = 0, slowLow = 0;
};

} // namespace gf
