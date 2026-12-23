/** texture_gain.h — input gain stage (automatic or manual)
 *
 *  Adapted from beads/gain_control.cc, Copyright 2019 Emilie Gillet, MIT
 *  licence (same terms as the files under beads/). The logic is upstream's;
 *  what changed is the plumbing:
 *
 *    - reads libDaisy's float buffers instead of the Beads codec's int32 frames
 *    - the tissd panel has no jack-detect switches, so "is the R input
 *      patched?" is a setting (mono) rather than something it can sense. In
 *      mono the L input feeds both channels.
 *
 *  AUTO: listens for kActiveTime seconds after a (re)start and settles on the
 *  gain that puts the loudest peak at 0.9 of full scale, up to kMaxGain
 *  (+32 dB). After that it only ever backs off quickly and creeps back slowly.
 *  MANUAL: gain_setting 1..255 maps to x1..x40 on a 4th-power curve.
 */

#pragma once

#include <algorithm>

#include "stmlib/dsp/dsp.h"
#include "stmlib/dsp/parameter_interpolator.h"

#include "beads/dsp/frame.h"

namespace texture
{
class GainControl
{
  public:
    enum SoftClippingMode
    {
        SOFT_CLIPPING_MODE_OFF,
        SOFT_CLIPPING_MODE_ON,
        SOFT_CLIPPING_MODE_DYNAMIC
    };

    void Init(float sample_rate, SoftClippingMode soft_clipping_mode, bool reset)
    {
        if(reset)
        {
            stable_agc_peak_ = agc_peak_ = peak_ = 0.5f;
            gain_                               = 1.0f;
            soft_clipping_amount_               = 0.0f;
            manual_gain_                        = 1.0f;
            time_                               = 0;
            active_time_                        = 0;
        }
        soft_clipping_mode_ = soft_clipping_mode;

        ignore_time_ = size_t(sample_rate * kIgnoreTime);

        bool no_readjust = !reset && time_ && time_ >= active_time_;
        active_time_     = size_t(sample_rate * (kIgnoreTime + kActiveTime));
        time_            = no_readjust ? active_time_ : 0;
        one_hertz_       = 1.0f / sample_rate;
        auto_gain_       = true;
    }

    /** Start the automatic level search over. */
    void Restart() { time_ = ignore_time_; }

    /** True while the automatic gain is still listening. */
    bool adjusting() const
    {
        return time_ < active_time_ && time_ > 0 && auto_gain_;
    }

    /** gain_setting: 0 = automatic, 1..255 = manual. */
    void Process(bool                active,
                 uint8_t             gain_setting,
                 bool                mono,
                 const float*        in_l,
                 const float*        in_r,
                 beads::FloatFrame*  out,
                 size_t              size)
    {
        using namespace stmlib;

        const float hz = float(size) * one_hertz_;
        if(time_ < ignore_time_)
        {
            agc_peak_ = 0.5f;
        }
        else if(time_ < active_time_)
        {
            SLOPE(agc_peak_,
                  peak_,
                  10.0f * hz, // Reduce gain in 0.1s if a peak is detected
                  2.0f * hz); // Adjust gain in 0.5s if the level is too low
            stable_agc_peak_ = agc_peak_;
        }
        else
        {
            SLOPE(agc_peak_,
                  peak_,
                  5.0f * hz, // Reduce gain in 0.2s if a peak is detected
                  // Recover from a peak reduction in 2.0s as long as the
                  // observed level isn't lower than what we measured during
                  // the learning phase. Otherwise, pump the gain in 100s.
                  (peak_ > stable_agc_peak_ ? 0.5f : 0.01f) * hz);
        }

        if(active)
        {
            if(time_ > ignore_time_ || peak_ > 0.001f)
                time_ += size;
            if(time_ >= active_time_)
                time_ = active_time_;
        }

        auto_gain_ = gain_setting == 0;

        float manual_gain = static_cast<float>(gain_setting) / 255.0f;
        manual_gain *= manual_gain;
        manual_gain *= manual_gain;
        manual_gain = kMinGain + (kMaxGain - kMinGain) * manual_gain;
        ONE_POLE(manual_gain_, manual_gain, 0.01f);

        const float optimal_gain
            = std::min(0.9f / std::min(agc_peak_, 0.9f), kMaxGain);
        const float gain = auto_gain_ ? optimal_gain : manual_gain_;

        float soft_clipping_amount;
        if(soft_clipping_mode_ == SOFT_CLIPPING_MODE_OFF)
        {
            soft_clipping_amount = 0.0f;
        }
        else if(soft_clipping_mode_ == SOFT_CLIPPING_MODE_ON)
        {
            soft_clipping_amount = 1.0f;
        }
        else
        {
            soft_clipping_amount = 2.0f * (manual_gain_ / optimal_gain - 0.75f);
            CONSTRAIN(soft_clipping_amount, 0.0f, 1.0f)
        }

        ParameterInterpolator gain_modulation(&gain_, gain, size);
        ParameterInterpolator soft_clipping_amount_modulation(
            &soft_clipping_amount_, soft_clipping_amount, size);
        for(size_t i = 0; i < size; i++)
        {
            float l = in_l[i];
            float r = mono ? in_l[i] : in_r[i];

            if(active)
            {
                const float peak = std::max(fabsf(l), fabsf(r));
                SLOPE(peak_, peak, 0.1f, 2.0f * one_hertz_);
            }

            const float g = gain_modulation.Next();
            l *= g;
            r *= g;

            if(!auto_gain_)
            {
                if(soft_clipping_mode_ == SOFT_CLIPPING_MODE_OFF)
                {
                    CONSTRAIN(l, -1.0f, +1.0f)
                    CONSTRAIN(r, -1.0f, +1.0f)
                }
                else
                {
                    // When the manual gain is enabled, crossfade between the
                    // clean, but possibly hard-clipped signal, and the
                    // soft-clipped signal.
                    const float amount = soft_clipping_amount_modulation.Next();
                    const float bias   = 0.05f;
                    const float soft_l
                        = (1.0f - bias) * SoftClip(l + bias) - bias;
                    const float soft_r
                        = (1.0f - bias) * SoftClip(r + bias) - bias;

                    CONSTRAIN(l, -1.0f, +1.0f)
                    CONSTRAIN(r, -1.0f, +1.0f)
                    l = Crossfade(l, soft_l, amount);
                    r = Crossfade(r, soft_r, amount);
                }
            }

            out[i].l = l;
            out[i].r = r;
        }
    }

  private:
    static constexpr float kIgnoreTime = 1.0f; // second
    static constexpr float kActiveTime = 5.0f; // second
    static constexpr float kMinGain    = 1.0f;
    static constexpr float kMaxGain    = 40.0f;

    float peak_;
    float agc_peak_;
    float stable_agc_peak_;
    float gain_;

    float            soft_clipping_amount_;
    SoftClippingMode soft_clipping_mode_;

    bool  auto_gain_;
    float manual_gain_;

    float one_hertz_;

    size_t time_;
    size_t ignore_time_;
    size_t active_time_;
};

} // namespace texture
