/** magnetic_mechanics.h — Magnetic's two "mechanical" sources
 *
 *  FlutterSource — gen~ FlutterSource. Plays Magnetic's recorded flutter
 *      displacement banks (Tilliander wow samples) slowly, at a rate tied to
 *      the Repeat time (shorter repeat = faster tape = faster flutter). Output
 *      is a read-head displacement in MILLISECONDS, as in gen (Tape in3).
 *      The recordings live in tarab_tables.h (decimated, looped, int8).
 *
 *  NoiseSource — gen~ NoiseSource. Magnetic plays 7 recorded tape-hiss
 *      profiles (30 s each) at a speed set by the Repeat time, wobbles them
 *      with the flutter, splits them at ~450 Hz, puts the low half through a
 *      resonant [lores~] and sends the result into the tape ('toEcho') and a
 *      quieter feed into the reverb ('toSpring'). 210 s of hiss can't live in
 *      flash, so the RECORDING is replaced by a fitted model of each profile
 *      (filtered noise + measured hum partials + AM, see tools/gen_tables.py)
 *      ticked on a virtual 44.1 kHz clock — and that virtual recording is
 *      read with a variable-speed Hermite head exactly like gen's sample()
 *      read, so the hiss still pitches up and down with tape speed.
 *      Everything after the read is a line-by-line port.
 */
#pragma once

#include "magnetic_dsp.h"
#include "tarab_tables.h"

namespace tarab
{
// ===========================================================================
class FlutterSource
{
  public:
    void Init(float sr)
    {
        sr_ = sr;
        for(auto& r : rd_)
            r = Reader();
        cur_ = 1;
        xf_  = 1.f;
    }

    /** sel: 0 = Lo-Fi, 1 = 201, 2 = Old & Dark (gen 'fluttselect')
     *  repeat01: Repeat dial 0..1 (10..1000 ms)
     *  wow01: the 'Wow' dial 0..1 (gen feeds depth = 100 * w^2) */
    void SetParams(int sel, float repeat01, float wow01)
    {
        if(sel != rd_[cur_].sel)
        {
            /* table change: crossfade 50 ms so the head doesn't jump */
            int nxt       = cur_ ^ 1;
            rd_[nxt].sel  = sel;
            rd_[nxt].ph   = 0.f;
            cur_          = nxt;
            xf_           = 0.f;
        }
        float frate = ((repeat01 * -0.98f) + 1.47f) * 0.197f; /* gen expr */
        frate_      = frate;
        float d     = 100.f * wow01 * wow01;
        fdepth_     = ((d * 0.99f + 0.01f) * 0.33f) * 0.022f + 0.009927f;
    }

    /** one sample of read-head displacement, in ms */
    float Process()
    {
        if(fdepth_ <= 0.01f)
            return 0.f;
        float v = rd_[cur_].Tick(frate_, sr_);
        if(xf_ < 1.f)
        {
            float o = rd_[cur_ ^ 1].Tick(frate_, sr_);
            v       = o + (v - o) * xf_;
            xf_ += 1.f / (0.05f * sr_);
        }
        return v * fdepth_ * fdepth_;
    }

  private:
    struct Reader
    {
        int   sel = 1;
        float ph  = 0.f;
        float Tick(float frate44, float sr)
        {
            const int8_t* t;
            int           n;
            float         rate, peak;
            Table(sel, t, n, rate, peak);
            /* gen advances 'frate' 44.1 kHz file samples per sample */
            ph += frate44 * rate / sr;
            if(ph >= (float)n)
                ph -= (float)n;
            int   i  = (int)ph;
            float fr = ph - (float)i;
            int   j  = i + 1 >= n ? 0 : i + 1;
            float a = t[i], b = t[j];
            return (a + (b - a) * fr) * (peak / 127.f);
        }
    };
    static void Table(int sel, const int8_t*& t, int& n, float& rate, float& peak)
    {
        if(sel == 0)
        {
            t = kFlut_lofi, n = kFlutLen_lofi, rate = kFlutRate_lofi, peak = kFlutPeak_lofi;
        }
        else if(sel == 1)
        {
            t = kFlut_r201, n = kFlutLen_r201, rate = kFlutRate_r201, peak = kFlutPeak_r201;
        }
        else
        {
            t = kFlut_old, n = kFlutLen_old, rate = kFlutRate_old, peak = kFlutPeak_old;
        }
    }

    float  sr_ = 48000.f;
    Reader rd_[2];
    int    cur_    = 1;
    float  xf_     = 1.f;
    float  frate_  = 0.2f;
    float  fdepth_ = 0.f;
};

// ===========================================================================
class NoiseSource
{
  public:
    void Init(float sr)
    {
        sr_ = sr;
        SetProfile(3);
        sp_s_ = 0.744f;
    }

    /** gen: noiseselect 0..6 =
     *  0 LoFi echos / 1 LoFi+rvrb / 2 201 echos / 3 201+rvrb /
     *  4 Old echos / 5 Old+rvrb / 6 Dark either */
    void SetProfile(int p)
    {
        if(p == prof_)
            return;
        prof_ = p;
        for(auto& s : st_)
            s[0] = s[1] = 0.f;
        for(int k = 0; k < kNoiseTones; k++)
            tph_[k] = 0.13f * (float)k;
    }

    /** noise: the Noise dial 0..100   character: 0..1
     *  repeat01: Repeat dial 0..1     delay_ms: Repeat time (tape speed) */
    void SetParams(float noise, float character, float repeat01, float delay_ms)
    {
        /* --- gen NoiseFeed message-rate maths --- */
        depth_ = clampf(sqrtf(fmaxf(noise, 0.f) / 50.f), 0.f, 1.f); /* depthGive */
        wob_   = noise * 0.0037f;
        float m = fmaxf(noise, 1.f) * 0.62f + 7.91f;
        lrq_    = (m / 69.f) * 0.142f + 0.63f;
        slrq_   = lrq_ - 0.41f;
        bb_     = (m + 224.f) * 0.00067f; /* speed glide, seconds */
        ndepth_ = noise * 0.000796f + character * 0.000802f;
        hdepth_ = ndepth_ * 0.704f;
        sdepth_ = fabsf((ndepth_ - 0.427f) * 0.09f);
        float r4 = powf(clampf(repeat01, 0.f, 1.f), 0.25f); /* prep_rep */
        split_   = (1.f - r4) * 37.f + 434.f;
        lrcf_    = r4 * 758.f + 760.f;
        slrcf_   = lrcf_ - 206.f;
        sp_      = clampf(186.f / fmaxf(delay_ms, 1.f), 0.14f, 1.46f);

        split_f_.SetFreq(split_, sr_);
        lores_.Set(lrcf_, lrq_, sr_);
        slores_.Set(slrcf_, slrq_, sr_);

        /* gen fig / gif / deep per profile */
        if(prof_ == 0 || prof_ == 6)
        {
            fig_ = 0.758578f, gif_ = 0.0625f, deep_ = depth_;
        }
        else if(prof_ == 1 || prof_ == 3 || prof_ == 5)
        {
            fig_ = 0.709289f, gif_ = 0.7071068f, deep_ = depth_ * depth_;
        }
        else
        {
            fig_ = 0.716143f, gif_ = 0.125f, deep_ = depth_;
        }
    }

    /** flutter_ms: FlutterSource output. Returns toEcho, writes toSpring. */
    float Process(float flutter_ms, float& to_spring)
    {
        if(depth_ <= 0.f)
        {
            to_spring = 0.f;
            return 0.f;
        }
        /* virtual tape: tick the fitted model at 44.1 kHz * speed */
        sp_s_ = sp_rs_.Process(sp_, bb_, sr_);
        frac_ += sp_s_ * (44100.f / sr_);
        while(frac_ >= 1.f)
        {
            frac_ -= 1.f;
            h_[0] = h_[1];
            h_[1] = h_[2];
            h_[2] = h_[3];
            h_[3] = TickModel();
        }
        float noizey = Hermite(h_[0], h_[1], h_[2], h_[3], frac_) * fig_;

        /* --- gen NoiseSource, line for line --- */
        float wobble = flutter_ms * wob_ * gif_ + 1.f;
        float x      = noizey * wobble;
        float lopole = split_f_.Lp(x);
        float hipole = x - lopole;
        float preres = lopole * ndepth_;
        float preplus = hipole * hdepth_ * 0.98605f;
        float postres = lores_.Lp(preres);
        float to_echo = (postres + preplus) * deep_;
        float sfeed   = preres * 0.707946f + hipole * 1.412538f;
        to_spring     = slores_.Lp(sfeed) * sdepth_ * depth_;
        return to_echo;
    }

  private:
    /** one 44.1 kHz sample of the fitted 'recording' */
    float TickModel()
    {
        const NoiseProfile& p = kNoise[prof_];
        float               x = rng_.Next() * 1.7320508f; /* unit variance */
        for(int s = 0; s < kNoiseSections; s++)
        {
            const float* c = p.sos[s];
            float        y = c[0] * x + st_[s][0];
            st_[s][0]      = c[1] * x - c[3] * y + st_[s][1];
            st_[s][1]      = c[2] * x - c[4] * y;
            x              = y;
        }
        for(int k = 0; k < kNoiseTones; k++)
        {
            if(p.tone_amp[k] <= 0.f)
                continue;
            tph_[k] += p.tone_hz[k] * (1.f / 44100.f);
            if(tph_[k] >= 1.f)
                tph_[k] -= 1.f;
            x += p.tone_amp[k] * SinTurn(tph_[k]);
        }
        if(p.am_depth > 0.f)
        {
            /* slow random AM (dropouts / level drift of the worn tapes) */
            am_lp_ += 2.85e-4f * (rng_.Next() - am_lp_);
            float u = am_lp_ * 84.f;
            x *= fmaxf(1.f + p.am_depth * u, 0.f);
        }
        return x;
    }

    float sr_ = 48000.f;
    int   prof_ = -1;
    Lcg   rng_;
    float st_[kNoiseSections][2] = {};
    float tph_[kNoiseTones]      = {};
    float am_lp_                 = 0.f;
    float h_[4]                  = {};
    float frac_                  = 0.f;

    RSmooth   sp_rs_;
    PoleZero6 split_f_;
    Lores     lores_, slores_;

    float sp_ = 0.744f, sp_s_ = 0.744f, bb_ = 0.16f;
    float depth_ = 1.f, wob_ = 0.f, lrq_ = 0.7f, slrq_ = 0.3f;
    float ndepth_ = 0.04f, hdepth_ = 0.028f, sdepth_ = 0.f;
    float split_ = 445.f, lrcf_ = 1291.f, slrcf_ = 1085.f;
    float fig_ = 0.709289f, gif_ = 0.7071068f, deep_ = 1.f;
};

} // namespace tarab
