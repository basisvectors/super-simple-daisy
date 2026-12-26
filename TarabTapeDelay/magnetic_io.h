/** magnetic_io.h — Magnetic's input and output stages
 *
 *  PreAmps — gen~ 'PreAmps' ('1x' quality). Every signal enters through a
 *      bass-managed tanh preamp: the DRY path gets a bright tanh + 15 kHz
 *      roll-off, the WET (to tape / reverb) path gets the Input gain and a
 *      darker tanh, low-passed lower as Character rises.
 *
 *  OutputStage — gen~ 'outputStageAndSaturation' ('1x') + 'add_fix':
 *      stereo width on the wet -> bass/treble shelves (bqShelfCoeffs.js, with
 *      shelf corners that move with Character) -> DJ filter (panel
 *      addition, not in Magnetic; replaces the treble knob, so the treble
 *      shelf sits at 0 dB) -> parabolic dry/wet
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
        SetParams(0.5f, 1.f, 0.25f, 0.f, 0.5f, 0.615385f, false);
    }

    /** mix 0..1, width 0..1, character 0..1, bass dB (-15..15),
     *  filter 0..1 (DJ filter: below 0.5 low-pass, above high-pass, 0.5
     *  bypass), intensity 0..1, poly: final saturator = polysat (Old/Dark).
     *  Call once per block. */
    void SetParams(float mix,
                   float width,
                   float character,
                   float bass_db,
                   float filter,
                   float intensity,
                   bool  poly)
    {
        const float treble_db = 0.f; /* the treble knob is now the DJ filter */
        mix_       = mix;
        /* width (gen smpsmooth .9995, here per block) -> rotation */
        width_ += (width - width_) * 0.008f;
        float w0 = width_ * 0.125f + 0.875f;
        wcos_    = cosf(w0 * kTwoPi);
        wsin_    = -sinf(w0 * kTwoPi);
        if(width_ > 0.9999f) /* full width = exactly no crosstalk */
        {
            wcos_ = 1.f;
            wsin_ = 0.f;
        }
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

        /* DJ filter on the wet path: noon = bypass (a 2 % dead zone),
         * left sweeps a low-pass 20 kHz -> 80 Hz, right a high-pass
         * 20 Hz -> 7 kHz, with resonance rising as it goes deeper. LP and
         * HP run in series all the time, so crossing noon never switches
         * a filter in or out; each one blends in from exactly 0 over the
         * first eighth of its side, so noon is bit-exact dry. Cutoffs glide
         * in the log domain (~3 ms) so knob noise can't zipper. */
        const float dead = 0.02f;
        float lx = clampf((0.5f - dead - filter) / (0.5f - dead), 0.f, 1.f);
        float hx = clampf((filter - 0.5f - dead) / (0.5f - dead), 0.f, 1.f);
        float lp_t = 20000.f * powf(80.f / 20000.f, lx);
        float hp_t = 20.f * powf(7000.f / 20.f, hx);
        lp_fc_ *= powf(lp_t / lp_fc_, 0.03f);
        hp_fc_ *= powf(hp_t / hp_fc_, 0.03f);
        lp_amt_ += (fminf(lx * 8.f, 1.f) - lp_amt_) * 0.03f;
        hp_amt_ += (fminf(hx * 8.f, 1.f) - hp_amt_) * 0.03f;
        for(int c = 0; c < 2; c++)
        {
            djlp_[c].Set(lp_fc_, 0.707f + 0.5f * lx, sr_);
            djhp_[c].Set(hp_fc_, 0.707f + 0.5f * hx, sr_);
        }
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
            float lp, hp, unused;
            djlp_[c].Process(shelved, lp, unused);
            shelved += (lp - shelved) * lp_amt_;
            djhp_[c].Process(shelved, unused, hp);
            shelved += (hp - shelved) * hp_amt_;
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
    float     mix_ = 0.5f, width_ = 1.f, wcos_ = 1.f, wsin_ = 0.f;
    float     biq_comp_ = 1.f, biq_comp_t_ = 1.f, comp_ = 1.f, comp_t_ = 1.f;
    float     inten_ = 1.f, inten_t_ = 1.f, poly_ = 0.f, poly_t_ = 0.f;
    RSmooth   mix_rs_;
    BiquadDf1 ls_[2], hs_[2];
    DcBlock   dc1_[2], dc2_[2], dc3_[2];
    Svf2      djlp_[2], djhp_[2];
    float     lp_fc_ = 20000.f, hp_fc_ = 20.f, lp_amt_ = 0.f, hp_amt_ = 0.f;
};

} // namespace tarab
