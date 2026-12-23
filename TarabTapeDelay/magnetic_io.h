/** magnetic_io.h — Magnetic's input and output stages
 *
 *  PreAmps — gen~ 'PreAmps' ('1x' quality). Every signal enters through a
 *      bass-managed tanh preamp: the DRY path gets a bright tanh + 15 kHz
 *      roll-off, the WET (to tape / reverb) path gets the Input gain and a
 *      darker tanh, low-passed lower as Character rises.
 *
 *  OutputStage — gen~ 'outputStageAndSaturation' ('1x') + 'add_fix':
 *      stereo width on the wet -> bass/treble shelves (bqShelfCoeffs.js, with
 *      shelf corners that move with Character) -> parabolic dry/wet
 *      crossfade -> Character gain trim -> final saturator (tanh for
 *      Lo-Fi/201, polysat for Old/Dark) -> DC blocks.
 */
#pragma once

#include "magnetic_dsp.h"

namespace tarab
{
class PreAmps
{
  public:
    void Init(float sr) { sr_ = sr; }

    /** input01: Input dial 0..2 (0..200 %); character 0..1;
     *  bass_hz: bass management highpass 26..110 Hz */
    void SetParams(float input01, float character, float bass_hz)
    {
        float x = clampf(input01, 0.f, 2.f);
        amp_    = clampf(x * x - x * 0.035142f, 0.f, 1.995262f);
        /* the panel sends character^2 to the preamp (gen) */
        charac_ += (character * character - charac_) * 0.05f;
        bass_ += (bass_hz - bass_) * 0.05f;
        for(int c = 0; c < 2; c++)
        {
            bm_[c].SetFreq(bass_, sr_);
            dlp_[c].SetFreq(15000.f, sr_);
            wlp_[c].SetFreq((1.f - charac_) * 9000.f + 6294.849121f, sr_);
        }
        amp_time_ = charac_ * 0.098f + 0.01f;
    }

    void Process(const float* in, float* dry, float* wet)
    {
        float wamp = wamp_.Process(amp_, amp_time_, sr_);
        for(int c = 0; c < 2; c++)
        {
            float plug = bm_[c].Hp(in[c]);
            float d    = tnhA(clampf(plug, -4.f, 4.f));
            d          = dlp_[c].Lp(ddc_[c].Process(d));
            dry[c]     = d;
            float w    = tnhC(clampf(d * wamp, -4.f, 4.f));
            wet[c]     = wdc_[c].Process(wlp_[c].Lp(w));
        }
    }

  private:
    float     sr_ = 48000.f, amp_ = 0.9649f, charac_ = 0.0625f, bass_ = 26.f;
    float     amp_time_ = 0.016f;
    RSmooth   wamp_;
    PoleZero6 bm_[2], wlp_[2];
    AllPole6  dlp_[2];
    DcBlock   ddc_[2], wdc_[2];
};

class OutputStage
{
  public:
    void Init(float sr)
    {
        sr_ = sr;
        SetParams(0.5f, 0.5f, 0.25f, 0.f, 0.f, 0.615385f, false);
    }

    /** mix 0..1, width 0..1, character 0..1, bass/treble dB (-15..15),
     *  intensity 0..1, poly: final saturator = polysat (Old/Dark) */
    void SetParams(float mix,
                   float width,
                   float character,
                   float bass_db,
                   float treble_db,
                   float intensity,
                   bool  poly)
    {
        mix_       = mix;
        /* width (gen smpsmooth .9995, here per block) -> rotation */
        width_ += (width - width_) * 0.008f;
        float w0 = width_ * 0.125f + 0.875f;
        wcos_    = cosf(w0 * kTwoPi);
        wsin_    = -sinf(w0 * kTwoPi);
        poly_t_    = poly ? 1.f : 0.f;
        /* shelf corners move with Character (bqShelfCoeffs.js) */
        float c2   = character * character;
        float c3   = c2 * c2;
        float ls_f = mtof(c3 * c3 * 8.659168f + 50.484539f);
        float hs_f = mtof((1.f - c2) * 14.375717f + 83.143707f);
        for(int c = 0; c < 2; c++)
        {
            ls_[c].SetLowShelf(ls_f, bass_db, sr_);
            hs_[c].SetHighShelf(hs_f, treble_db, sr_);
        }
        biq_comp_t_ = dbtoa(clampf(1.5f - 0.5f * (bass_db + treble_db), -4.f, 1.f));
        comp_t_     = dbtoa(0.0017824f - character * 1.10744f);
        inten_t_    = dbtoa(intensity); /* 'miniscule push for 1x' */
    }

    void Process(const float* dry, const float* wet, float* out)
    {
        /* smoothers (gen smpsmooth .9995 / rsmooth .025) */
        biq_comp_ += (biq_comp_t_ - biq_comp_) * 0.0005f;
        comp_ += (comp_t_ - comp_) * 0.0005f;
        inten_ += (inten_t_ - inten_) * 0.0005f;
        poly_ += (poly_t_ - poly_) * 0.002f;
        float x0 = mix_rs_.Process(mix_, 0.025f, sr_);

        /* stereo width: W=0 mono, 0.5 default, 1 full */
        const float cs = wcos_, sn = wsin_;
        float swL = wet[0] * cs + wet[1] * sn;
        float swR = wet[0] * sn + wet[1] * cs;
        float sw[2] = {swL, swR};

        /* parabolic crossfade */
        float xx = x0 * x0;
        float x1 = 1.f - xx, x2 = x0 + x0 - xx;
        const float od = 1.072766f; /* dbtoa(0.610427), gen 'saturate' */
        for(int c = 0; c < 2; c++)
        {
            float shelved = hs_[c].Process(ls_[c].Process(sw[c])) * biq_comp_;
            float m       = dry[c] * x1 + shelved * x2;
            float pre     = dc1_[c].Process(m * comp_);
            float v       = clampf(pre * od, -4.f, 4.f);
            float ts      = tnhLam(v);
            if(poly_ > 0.001f)
                ts = ts + (polysat(v) - ts) * poly_;
            float sat = dc2_[c].Process(ts * inten_ * (1.f / od));
            out[c]    = dc3_[c].Process(sat) * 0.97604f; /* add_fix */
        }
    }

  private:
    float     sr_ = 48000.f;
    float     mix_ = 0.5f, width_ = 0.5f, wcos_ = 0.9239f, wsin_ = 0.3827f;
    float     biq_comp_ = 1.f, biq_comp_t_ = 1.f, comp_ = 1.f, comp_t_ = 1.f;
    float     inten_ = 1.f, inten_t_ = 1.f, poly_ = 0.f, poly_t_ = 0.f;
    RSmooth   mix_rs_;
    BiquadDf1 ls_[2], hs_[2];
    DcBlock   dc1_[2], dc2_[2], dc3_[2];
};

} // namespace tarab
