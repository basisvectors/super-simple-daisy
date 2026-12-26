/** magnetic_spring.h — algorithmic spring tank (stands in for Magnetic's
 *  convolution reverb)
 *
 *  Magnetic convolves with recorded spring / plate / hall IRs (6 s stereo
 *  files). A 6 s stereo partitioned convolution doesn't fit the Daisy's CPU
 *  next to the tape model, so this is a physically-flavoured spring tank
 *  after Välimäki, Parker & Abel, "Parametric Spring Reverberation Effect"
 *  (JAES 2010):
 *
 *      in -> band-limit -> [ + -> N stretched allpasses -> loop delay
 *                            ^       (the dispersion =     (spring transit,
 *                            |        the 'boing' chirps)   slow wobble)
 *                            +---- g x damping LP x DC HP <-----+---> out
 *
 *  A stretched allpass (a + z^-K) / (1 + a z^-K) delays high frequencies
 *  more than low ones below fs/2K; 20-24 in series smear each transit into
 *  the descending chirp that makes a spring sound like a spring. Two springs
 *  per side with different lengths (like a real 2- or 3-spring pan) give
 *  density and an uncorrelated stereo image.
 *
 *  The four voicings mirror Magnetic's spring IR menu (Dub / Dark / Metal /
 *  Shiny) and were tuned against measurements of those IRs: RT60 ~3 s flat
 *  to 4 kHz, energy 150 Hz-5 kHz, transit periods 15-64 ms
 *  (see README "Spring tuning").
 */
#pragma once

#include <cstring>
#include "magnetic_dsp.h"

namespace tarab
{
enum SpringType
{
    SPRING_DUB = 0,
    SPRING_DARK,
    SPRING_METAL,
    SPRING_SHINY,
    NUM_SPRINGS
};

class SpringTank
{
  public:
    static constexpr int kLines  = 4; /* L: 0,1   R: 2,3 */
    static constexpr int kMaxAp  = 24;
    static constexpr int kMaxK   = 8;
    static constexpr int kDlyLen = 4096; /* 85 ms @ 48k */

    struct Voice
    {
        float t_ms[kLines]; /* spring transit times */
        float rt60;         /* seconds */
        float a;            /* allpass coefficient */
        int   K;            /* allpass stretch */
        int   n_ap;         /* allpasses per spring */
        float lp_hz;        /* loop damping */
        float hp_hz;        /* input low cut */
        float mod_ms;       /* transit wobble depth */
        float gain;         /* output trim */
    };

    void Init(float sr)
    {
        sr_ = sr;
        memset(ap_, 0, sizeof(ap_));
        memset(dly_, 0, sizeof(dly_));
        for(int i = 0; i < kLines; i++)
        {
            fb_[i]   = 0.f;
            mph_[i]  = 0.23f * (float)i;
            lp_[i]   = PoleZero6();
            dchp_[i] = AllPole6();
        }
        wp_   = 0;
        ki_   = 0;
        type_ = -1;
        pending_ = SPRING_DUB;
        fade_    = 0.f;
        Apply(SPRING_DUB);
    }

    void SetType(int t)
    {
        if(t < 0 || t >= NUM_SPRINGS)
            return;
        pending_ = t;
    }
    int Type() const { return pending_; }
    /** empty the springs: same 20 ms fade-out / zero / fade-in as a voice
     *  change */
    void Clear() { clear_ = true; }

    /** mono-ish stereo in (summed, like a real pan), stereo out */
    void Process(float inL, float inR, float& outL, float& outR)
    {
        /* voice change: fade out, swap + clear, fade in (20 ms each) */
        if(pending_ != type_ || clear_)
        {
            fade_ -= kFadeK;
            if(fade_ <= 0.f)
            {
                fade_ = 0.f;
                memset(ap_, 0, sizeof(ap_));
                memset(dly_, 0, sizeof(dly_));
                for(int i = 0; i < kLines; i++)
                    fb_[i] = 0.f;
                Apply(pending_);
                clear_ = false;
            }
        }
        else if(fade_ < 1.f)
            fade_ = fminf(fade_ + kFadeK, 1.f);

        /* dual mono (panel change): the left input drives the left pair
         * of springs and the right input the right pair, so nothing
         * crosses between channels (Magnetic summed L+R into all four) */
        float xin[2] = {in_lp_[0].Lp(in_hp_[0].Hp(inL)),
                        in_lp_[1].Lp(in_hp_[1].Hp(inR))};

        float y[kLines];
        const int K = v_.K;
        for(int s = 0; s < kLines; s++)
        {
            float v = xin[s >> 1] + fb_[s];
            /* dispersion: stretched allpass chain */
            float* bank = &ap_[s][0][0];
            for(int k = 0; k < v_.n_ap; k++)
            {
                float* b  = bank + k * kMaxK;
                float  wo = b[ki_];
                float  u  = v - v_.a * wo;
                v         = v_.a * u + wo;
                b[ki_]    = u;
            }
            dly_[s][wp_] = v;
            /* transit with a slow wobble (springs never sit still) */
            mph_[s] += mrate_[s];
            if(mph_[s] >= 1.f)
                mph_[s] -= 1.f;
            float t   = tsamp_[s] + modsamp_ * SinTurn(mph_[s]);
            float rp  = (float)wp_ - t;
            float fl  = floorf(rp);
            int   i   = (int)fl;
            float fr  = rp - fl;
            float d0  = dly_[s][i & (kDlyLen - 1)];
            float d1  = dly_[s][(i + 1) & (kDlyLen - 1)];
            float d   = d0 + (d1 - d0) * fr;
            d         = lp_[s].Lp(d);
            d         = dchp_[s].Hp(d);
            fb_[s]    = d * g_[s];
            y[s]      = d;
        }
        wp_ = (wp_ + 1) & (kDlyLen - 1);
        if(++ki_ >= K)
            ki_ = 0;

        float g = v_.gain * fade_;
        outL    = (y[0] - y[1]) * g; /* opposite-polarity pickups widen */
        outR    = (y[2] - y[3]) * g;
    }

    static const Voice& VoiceOf(int t)
    {
        static const Voice kV[NUM_SPRINGS] = {
            /* Dub: the RE-201 pan, dark-ish, ~3 s, 37-48 ms transits */
            {{37.1f, 43.7f, 41.3f, 47.9f}, 3.35f, 0.62f, 6, 24, 4500.f, 110.f, 0.15f, 1.0f},
            /* Dark: long springs, heavy damping (the 63 ms 'Dark Spring') */
            {{57.3f, 63.7f, 61.1f, 69.9f}, 3.45f, 0.66f, 8, 24, 2400.f, 180.f, 0.20f, 1.1f},
            /* Metal: short bright springs, splashy */
            {{15.2f, 17.9f, 16.6f, 19.3f}, 3.9f, 0.55f, 5, 20, 5200.f, 250.f, 0.08f, 0.8f},
            /* Shiny: open top end, shorter tail */
            {{21.7f, 25.9f, 23.3f, 27.7f}, 2.8f, 0.50f, 4, 20, 7500.f, 150.f, 0.10f, 0.85f},
        };
        return kV[t];
    }

  private:
    void Apply(int t)
    {
        type_ = t;
        v_    = VoiceOf(t);
        if(v_.K > kMaxK)
            v_.K = kMaxK;
        if(v_.n_ap > kMaxAp)
            v_.n_ap = kMaxAp;
        ki_ = 0;
        /* allpass chain group delay at low frequency, in samples */
        float gd = (float)v_.n_ap * (float)v_.K * (1.f - v_.a) / (1.f + v_.a);
        for(int s = 0; s < kLines; s++)
        {
            tsamp_[s]   = fminf(v_.t_ms[s] * sr_ * 0.001f, (float)kDlyLen - 64.f);
            float loop  = (tsamp_[s] + gd) / sr_;
            g_[s]       = powf(10.f, -3.f * loop / v_.rt60);
            mrate_[s]   = (0.31f + 0.17f * (float)s) / sr_;
            lp_[s].SetFreq(v_.lp_hz, sr_);
            dchp_[s].SetFreq(40.f, sr_);
        }
        modsamp_ = v_.mod_ms * sr_ * 0.001f;
        for(int c = 0; c < 2; c++)
        {
            in_hp_[c].SetFreq(v_.hp_hz, sr_);
            in_lp_[c].SetFreq(fminf(v_.lp_hz * 1.2f, 0.45f * sr_), sr_);
        }
    }

    static constexpr float kFadeK = 1.f / 960.f; /* 20 ms @ 48k */

    float     sr_ = 48000.f;
    Voice     v_{};
    int       type_ = -1, pending_ = SPRING_DUB;
    bool      clear_ = false;
    float     fade_ = 0.f;
    float     ap_[kLines][kMaxAp][kMaxK];
    float     dly_[kLines][kDlyLen];
    int       wp_ = 0, ki_ = 0;
    float     fb_[kLines] = {}, g_[kLines] = {}, tsamp_[kLines] = {};
    float     mph_[kLines] = {}, mrate_[kLines] = {}, modsamp_ = 0.f;
    PoleZero6 lp_[kLines], in_hp_[2], in_lp_[2];
    AllPole6  dchp_[kLines];
};

} // namespace tarab
