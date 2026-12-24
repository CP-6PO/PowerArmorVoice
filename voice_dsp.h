// Fallout 4's power armour helmet voice effect.
//
// The chain (Fallout4.esm, AECH 00058594 "AudioEffectChainPowerArmorHelmet"):
//     BSOverdrive  ->  BSStateVariableFilter (high-pass, 1000 Hz, Q 1.8)
//
// The arithmetic follows Fallout 4 1.10.163: the overdrive processor at 0x141b04da0 with its
// setup at 0x141b04690, and the filter processor at 0x141b05090 with its setup at 0x141b04a20
// and 0x141b046e0. All of it is 32-bit float, as in the game.
#pragma once
#include <math.h>

namespace dsp {

struct Settings {
    // Overdrive. All four are linear; the ini gives them in dB, as the Creation Kit does.
    float inputGain, outputGain, highThreshold, lowThreshold;
    // Filter. mode: 0 high-pass, 1 low-pass, 2 band-pass, 3 notch.
    float frequency, q;
    int   mode;
};

// The exact values stored in Fallout4.esm.
inline Settings Fallout4Settings() {
    Settings s;
    s.inputGain     = 0.1496235728263855f;   // -16.5 dB
    s.outputGain    = 1.258925437927246f;    //  +2.0 dB
    s.highThreshold = 0.8912509083747864f;   //  -1.0 dB
    s.lowThreshold  = 0.1412537395954132f;   // -17.0 dB
    s.frequency     = 1000.0f;
    s.q             = 1.7999999523162842f;
    s.mode          = 0;
    return s;
}

class Overdrive {
    float in_, out_, low_, high_, inverseSpan_, ratio_;
public:
    explicit Overdrive(const Settings& s)
        : in_(s.inputGain), out_(s.outputGain), low_(s.lowThreshold), high_(s.highThreshold),
          inverseSpan_(1.0f / (s.highThreshold - s.lowThreshold)),
          ratio_(s.highThreshold / s.lowThreshold) {}

    float Process(float sample) const {
        const float x = sample * in_;
        const float magnitude = fabsf(x);
        float y;
        if (magnitude < low_) {
            y = x * ratio_;
        } else if (magnitude > high_) {
            y = x < 0.0f ? -1.0f : 1.0f;
        } else {
            const float over = magnitude - low_;
            const float curve = (over * inverseSpan_ - 2.0f) * over - high_;
            y = x < 0.0f ? curve : -curve;
        }
        return y * out_;
    }
};

class StateVariableFilter {
    static const int kMaxChannels = 8;
    float low_[kMaxChannels], band_[kMaxChannels];
    float coefficient_, damping_;
    int mode_;
public:
    StateVariableFilter(const Settings& s, float sampleRate)
        : coefficient_(sinf(s.frequency * 3.1415927f / sampleRate) * 2.0f),
          damping_(1.0f / s.q), mode_(s.mode) {
        for (int i = 0; i < kMaxChannels; ++i) low_[i] = band_[i] = 0.0f;
    }

    float Process(float in, int channel) {
        float out[4];
        const float residual = in - low_[channel];
        const float damped   = band_[channel] * damping_;
        const float high     = residual - damped;
        const float band     = coefficient_ * high + band_[channel];
        const float low      = coefficient_ * band + low_[channel];
        out[0] = high;
        out[1] = low;
        out[2] = band;
        out[3] = low + high;
        band_[channel] = band;
        low_[channel]  = low;
        return out[mode_];
    }
};

// Runs the chain over 16-bit PCM in place and returns the peak the effect reached (1.0 = full scale).
//
// Fallout 4 works in float to the end, so a line may pass 1.0 and is only turned down later by the
// volume controls. New Vegas takes 16-bit samples, where the same line would clip. A line that
// passes 1.0 is turned down as a whole to fit instead, which keeps its shape.
inline float ProcessPcm16(short* samples, unsigned frames, unsigned channels, float sampleRate,
                          const Settings& settings) {
    if (!samples || !frames || channels < 1 || channels > 8 || sampleRate < 1.0f) return 0.0f;

    float peak = 0.0f;
    {
        const Overdrive drive(settings);
        StateVariableFilter filter(settings, sampleRate);
        const short* p = samples;
        for (unsigned f = 0; f < frames; ++f)
            for (unsigned c = 0; c < channels; ++c) {
                const float a = fabsf(filter.Process(drive.Process(*p++ * (1.0f / 32768.0f)), (int)c));
                if (a > peak) peak = a;
            }
    }

    // Only reachable with odd ini values: a filter that runs away leaves the line as it was.
    if (!(peak < 100.0f)) return -1.0f;

    const float scale = 32767.0f / (peak > 1.0f ? peak : 1.0f);
    const Overdrive drive(settings);
    StateVariableFilter filter(settings, sampleRate);
    for (unsigned f = 0; f < frames; ++f)
        for (unsigned c = 0; c < channels; ++c, ++samples) {
            float y = filter.Process(drive.Process(*samples * (1.0f / 32768.0f)), (int)c) * scale;
            y = y < 0.0f ? y - 0.5f : y + 0.5f;
            if (y > 32767.0f) y = 32767.0f; else if (y < -32768.0f) y = -32768.0f;
            *samples = (short)y;
        }
    return peak;
}

} // namespace dsp
