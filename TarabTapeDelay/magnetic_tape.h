/** magnetic_tape.h — the Magnetic tape system (gen~ 'Tape'), ported
 *
 *  A port of the TAPE SYSTEM GENEXPR codebox of Magnetic.amxd, the Space
 *  Echo model at the heart of the device. Its structure, constants and
 *  quirks are kept, including the ones its author marks as intentionally
 *  'wrong'. Magnetic's 'Processing 1x' quality setting (the device default)
 *  is the one ported.
 *
 *  SIGNAL FLOW (per channel, per sample — same order as gen):
 *
 *    in -x(1-hold)-> + fb --> [record amp: drive x saturator]  --> TAPE
 *                    ^                (bypassed by Hold)            |
 *                    |                                              v
 *                    |       3 playback heads at D, 2D, 3D, each with its
 *                    |       own flutter/'munge' offsets + capstan wow
 *                    |                                              |
 *                    |               MODE SELECTOR (12 head/reverb combos,
 *                    |               L/R head swaps as in the original)
 *                    |                                              |
 *                    |               TRAP FILTERS (style topology)  |
 *                    |               x feeder compression ('hysteresis')
 *                    |               -> softStatic -> dcblock        |
 *                    +---- x intensity (0..130%) <------------------+--> out
 *
 *  WHAT IS DIFFERENT FROM GEN, AND WHY
 *   - Heads 2/3: gen cascades two extra 1 s delay lines off head 1. Here all
 *     heads read the one tape at 2D/3D — the same thing physically, with the
 *     same flutter-offset arithmetic, and it lets head 1 go past 1 s.
 *   - Mode changes, Hold, reverse and style changes crossfade (gen hard-
 *     switches them, syncing Hold to the loop point and gating the loop with
 *     a trapezoid to hide the jump). Wow/flutter fade out with Hold instead
 *     of being cut, so engaging Hold never jumps the read heads.
 *   - Reverse ('Loop' style, the Magnetic default) uses two sin^2-windowed
 *     heads per playback head instead of one trapezoid-gated head: no
 *     per-loop level dip. Feedback in reverse comes from the forward head
 *     through the '201' filters exactly as gen does it.
 *   - Coefficients of smoothed filters update per block, not per sample.
 */
#pragma once

#include <cstring>
#include "magnetic_dsp.h"

namespace tarab
{
/** tape length: 2^19 samples = 10.9 s @ 48 kHz. Reverse on head 3 reads up
 *  to 4 D behind the write head, so head 1 can go to ~2.7 s. */
constexpr int   kTapeLenLog2 = 19;
constexpr int   kTapeLen     = 1 << kTapeLenLog2;
constexpr int   kTapeMask    = kTapeLen - 1;
constexpr float kMaxDelayMs  = 2500.f;

/** Magnetic's 'master style' (the Lo-Fi / 201 / Old / Dark tabs) */
enum Style
{
    STYLE_LOFI = 0,
    STYLE_201,
    STYLE_OLD,
    STYLE_DARK,
    NUM_STYLES
};

struct TapeParams
{
    float delay_ms  = 250.f;     /**< Repeat Rate (head 1) */
    float intensity = 0.615385f; /**< 0..1, 1 = 130 % */
    float character = 0.25f;     /**< Character slider 0..1 */
    float wow       = 0.007014f; /**< gen 'wow' (computed by the panel) */
    float hysteresis = 0.0002f;  /**< gen 'hysterisis' */
    float holdatten = 0.999999f; /**< loop gain in Hold */
    float freqatten = 1.f;       /**< '201' loop LP scaling by delay time */
    int   mode      = 5;         /**< Mode Selector 1..12 */
    int   style     = STYLE_201;
    bool  hold      = false;
    bool  reverse   = false;
    bool  cross     = false; /**< Magnetic's L/R head swaps; false = dual mono */
};

class MagneticTape
{
  public:
    /** Call once after the object is in SDRAM; zeroes the tape (SDRAM is
     *  not zeroed at boot) */
    void Init(float sr)
    {
        sr_ = sr;
        memset(tape_, 0, sizeof(tape_));
        memset(munge_, 0, sizeof(munge_));
        w_          = 0;
        mw_         = 0;
        D_          = 250.f * sr * 0.001f;
        for(int i = 0; i < kSrc; i++)
            gL_[i] = gR_[i] = 0.f;
        topo_ = prev_topo_ = 0;
        nl_ = prev_nl_ = 0;
        style_xf_      = 1.f;
        for(int c = 0; c < 2; c++)
        {
            thin_hp_[c] = AllPole6{};
            thin_lp_[c] = AllPole6{};
            thin_hp_[c].SetFreq(kThinHpHz, sr);
            thin_lp_[c].SetFreq(kThinLpHz, sr);
        }
        rmul_ = rm0_ = 0.5f;
        freqmult_[0] = 1.f;
        freqmult_[1] = 0.72f;
        freqmult_[2] = 1.f;
        freqmult_[3] = 1.5f;
        freqatt_     = 1.f;
        blk_k_       = 0.f;
    }

    /** Block-rate parameter update. n = samples in this block. */
    void SetParams(const TapeParams& p, int n)
    {
        const float sr = sr_;
        /* smpsmooth(0.9995) applied once per block instead of per sample */
        if(n != blk_n_)
        {
            blk_n_ = n;
            blk_k_ = 1.f - powf(0.9995f, (float)n);
        }
        hold_    = p.hold;
        reverse_ = p.reverse;
        char_    = p.character;
        hyst_    = p.hysteresis;
        D_target_ = clampf(p.delay_ms, 10.f, kMaxDelayMs) * sr * 0.001f;

        /* style -> topology + loop non-linearity (gen routeMasterStyle) */
        static const int kTopo[NUM_STYLES] = {1, 0, 2, 3};
        static const int kNl[NUM_STYLES]   = {2, 0, 1, 3};
        int              st                = p.style < 0 ? 0 : (p.style >= NUM_STYLES ? NUM_STYLES - 1 : p.style);
        if(kTopo[st] != topo_)
        {
            prev_topo_ = topo_;
            prev_nl_   = nl_;
            topo_      = kTopo[st];
            nl_        = kNl[st];
            style_xf_  = 0.f;
            ResetTopo(topo_);
        }

        /* FEEDBACK & HOLD STAGE ('1x' quality) */
        float prefeedamp = (topo_ != 3) ? 1.333f : 1.211f;
        float isn        = p.intensity;
        fbamp_target_    = hold_ ? p.holdatten : isn * prefeedamp;
        holdatten_       = p.holdatten;

        float is2   = isn * isn;
        float char2 = char_ * char_;
        float resmod0 = char2 * 0.08736f + is2 + 0.01f;
        float resmod1 = char_ + 0.01f;

        /* AMP SIMULATION ('1x': static modifier, 'character' as mini drive) */
        doppel_agc_ = dbtoa(0.7071068f * (char_ * 3.f));

        /* trap filter parameter smoothing (gen smpsmooth .9995) */
        float rmul_t = (isn * resmod1) * 0.99f + 0.01f;
        float rm0_t  = fmaxf(resmod0, 0.f) * 0.45264f + 0.04f;
        rmul_ += (rmul_t - rmul_) * blk_k_;
        rm0_ += (rm0_t - rm0_) * blk_k_;
        float rm105  = resmod1 * 0.666667f;
        float rm1025 = rm105 * 0.666667f;
        float rm01   = rm0_ + rm105;
        freqatt_ += (p.freqatten - freqatt_) * blk_k_;

        /* per-topology targets (gen RECORD HEAD TRAP FILTERS STAGE) */
        float fm1 = isn * -0.06f + 0.72f;
        float fm2 = ((clampf(is2, 0.5f, 1.f) * 2.f) - 1.f) * -0.07f + 1.f;
        float fm3 = isn + 1.f;
        freqmult_[1] += (fm1 - freqmult_[1]) * blk_k_;
        freqmult_[2] += (fm2 - freqmult_[2]) * blk_k_;
        freqmult_[3] += (fm3 - freqmult_[3]) * blk_k_;

        for(int c = 0; c < 2; c++)
        {
            Topo& t = topo_st_[c];
            /* 0 '201': one-poles */
            t.lp201.SetFreq(2000.f * freqatt_, sr);
            t.hp201.SetFreq(147.f, sr);
            /* 1 'Lo-Fi': pole/zero LP, then flipped lores as a dirty HP */
            t.pz.SetFreq(2240.f * freqmult_[1], sr);
            t.lores.Set((c ? 36.f : 35.f) * rmul_, rm0_ * rmul_, sr);
            /* 2 'Old': sallen & key LP, then a 'wrong' one-pole HP */
            {
                float rmod = rm0_ * ((is2 * -0.875f) + 1.f);
                float rmd  = fminf(rm01 * ((is2 * -0.875f) + 1.f) + rm1025, 0.97f);
                t.sk_old.Set(3699.f * freqmult_[2], rmod, sr);
                t.hp_old.SetFreq(214.f * rmd, sr);
            }
            /* 3 'Dark': sallen & key LP, then sallen & key 'HP hack' */
            {
                float rmod = rm0_ * (1.f - is2 * 0.5f);
                float rmd  = ((fminf(rm01 * (1.f - is2 * 0.5f), 0.97f) * rmul_) * is2) * 0.808f;
                t.sk_dark1.Set(3699.f * freqmult_[3], rmod, sr);
                t.sk_dark2.Set((c ? 148.f : 145.f) * rmul_, fmaxf(rmd, 0.11f), sr);
            }
            /* reverse feedback path is always '201' (gen) */
            rev_lp_[c].SetFreq(2000.f * freqatt_, sr);
            rev_hp_[c].SetFreq(147.f, sr);
        }

        /* hysteresis attack coefficients, 'skewed on purpose' */
        static const float kHat[4][2] = {
            {0.001f, 0.0002f}, {0.0001f, 0.0001f}, {0.002f, 0.002f}, {0.003f, 0.002f}};
        hat_[0] = kHat[topo_][0];
        hat_[1] = kHat[topo_][1];

        /* wow (gen CAPSTAN & PINCH ROLLER STAGE) */
        wow_target_ = p.wow;

        /* MODE SELECTOR -> per-source gains */
        ModeGains(p.mode, hold_, gLt_, gRt_);
        if(!p.cross)
            DualMono(gLt_, gRt_);
    }

    /** One stereo sample. flutter_ms = FlutterSource output (gen in3). */
    void Process(float InLeft, float InRight, float flutter_ms, float& outL, float& outR)
    {
        const float sr = sr_;

        /* smoothed control signals */
        hs_ += ((hold_ ? 1.f : 0.f) - hs_) * 0.0005f;   /* smpsmooth .9995 */
        float invhs = 1.f - hs_;
        D_ += (D_target_ - D_) * (0.693147f / (0.1247f * sr)); /* rsmooth */
        fbamp_ += (fbamp_target_ - fbamp_) * (0.001f * 44100.f / sr); /* cpsm */
        revx_ += ((reverse_ ? 1.f : 0.f) - revx_) * kRevK;
        if(style_xf_ < 1.f)
            style_xf_ = fminf(style_xf_ + kStyleK, 1.f);
        for(int i = 0; i < kSrc; i++)
        {
            gL_[i] += (gLt_[i] - gL_[i]) * kGainK;
            gR_[i] += (gRt_[i] - gR_[i]) * kGainK;
        }

        /* mechanical noise: flutter + delayed copies ('munge heads') */
        float F = flutter_ms * sr * 0.001f * invhs;
        munge_[mw_] = F;
        float M1    = munge_[(mw_ - kMunge1) & kMungeMask];
        float M2    = munge_[(mw_ - kMunge2) & kMungeMask];
        mw_         = (mw_ + 1) & kMungeMask;

        /* CLEAR (double-tap B): fade out, zero the tape in slices, fade in */
        if(clr_state_ == 1)
        {
            clr_gain_ -= kClrFade;
            if(clr_gain_ <= 0.f)
            {
                clr_gain_  = 0.f;
                clr_pos_   = 0;
                clr_state_ = 2;
            }
        }
        else if(clr_state_ == 2)
        {
            memset(&tape_[0][clr_pos_], 0, kClrChunk * sizeof(float));
            memset(&tape_[1][clr_pos_], 0, kClrChunk * sizeof(float));
            fbL_ = fbR_ = 0.f;
            clr_pos_ += kClrChunk;
            if(clr_pos_ >= kTapeLen)
                clr_state_ = 3;
        }
        else if(clr_state_ == 3)
        {
            clr_gain_ += kClrFade;
            if(clr_gain_ >= 1.f)
            {
                clr_gain_  = 1.f;
                clr_state_ = 0;
            }
        }

        /* INPUTS / FEEDBACK */
        float inL = InLeft * invhs, inR = InRight * invhs;
        float wdL = (fbL_ + inL) * clr_gain_, wdR = (fbR_ + inR) * clr_gain_;

        /* SATURATION STAGE ('1x': Amix 1.001152, Cmix 0.988553) */
        float satL = Sat(nl_, wdL * 1.001152f * doppel_agc_);
        float satR = Sat(nl_, wdR * 1.001152f * doppel_agc_);
        if(style_xf_ < 1.f)
        {
            float oL = Sat(prev_nl_, wdL * 1.001152f * doppel_agc_);
            float oR = Sat(prev_nl_, wdR * 1.001152f * doppel_agc_);
            satL     = oL + (satL - oL) * style_xf_;
            satR     = oR + (satR - oR) * style_xf_;
        }
        satL *= 0.988553f;
        satR *= 0.988553f;

        /* MIX STAGE: Hold records the loop back unprocessed */
        float tapeL = wdL * hs_ + satL * invhs;
        float tapeR = wdR * hs_ + satR * invhs;

        /* RECORD TO TAPE */
        w_ = (w_ + 1) & kTapeMask;
        tape_[0][w_] = tapeL;
        tape_[1][w_] = tapeR;

        /* CAPSTAN WOW: 'reel' sine (4 s tape loop) x loop-phase triangle */
        float D = D_;
        loop_ph_ += 1.f / D;
        if(loop_ph_ >= 1.f)
            loop_ph_ -= 1.f;
        reel_ph_ += 1.f / (4.f * sr);
        if(reel_ph_ >= 1.f)
            reel_ph_ -= 1.f;
        wctrl_ += (wow_target_ - wctrl_) * 0.0005f;
        float tri   = loop_ph_ < 0.5f ? loop_ph_ * 2.f : 2.f - loop_ph_ * 2.f;
        float wlfo  = SinTurn(reel_ph_) * (tri * 0.45f + 0.225f);
        float ctrl  = wlfo * wctrl_;
        float capw  = ctrl * (1.f - 0.775f * revx_); /* less wow in reverse */
        float wowA  = capw + (char_ * 0.0003f - 0.000075f);
        float wowS  = wowA * (4.249f * sr * 0.001f) * invhs;

        /* reverse head phase ('Loop' reverse) */
        bool rev_on = revx_ > 0.0005f;
        float rw1 = 0.f, rw2 = 0.f, rp2 = 0.f;
        if(rev_on)
        {
            rev_ph_ += 1.f / D;
            if(rev_ph_ >= 1.f)
                rev_ph_ -= 1.f;
            rp2 = rev_ph_ + 0.5f;
            if(rp2 >= 1.f)
                rp2 -= 1.f;
            float a = SinTurn(rev_ph_ * 0.5f), b = SinTurn(rp2 * 0.5f);
            rw1     = a * a;
            rw2     = b * b;
        }

        /* PLAYBACK HEADS — the 9 sources the Mode Selector draws from
         * (gen naming): 0 TH1L 1 TH1R 2 TH2L 3 TH2R 4 TH3L 5 TH3R
         *               6 TH2R(-404) 7 TH2L(+404) 8 TH3L(-404)
         * TH3L/TH3R are cross-fed in gen (head3L records TH2R): kept. */
        const float o404 = 404.f * sr / 44100.f;
        const int   ch[kSrc]   = {0, 1, 0, 1, 1, 0, 1, 0, 1};
        const float kk[kSrc]   = {1, 1, 2, 2, 3, 3, 2, 2, 3};
        const float ex[kSrc]   = {-F,           -M1,
                                  -F + M2,      -M1 + F,
                                  -M1 + 2.f * F, M2,
                                  -M1 + F - o404, -F + M2 + o404,
                                  -M1 + 2.f * F - o404};
        float src[kSrc];
        float allL = 0.f, allR = 0.f; /* forward head 1 ('AllPlay') */
        for(int i = 0; i < kSrc; i++)
        {
            bool need = (fabsf(gL_[i]) + fabsf(gR_[i]) > 1e-5f) || i < 2;
            if(!need)
            {
                src[i] = 0.f;
                continue;
            }
            float e   = ex[i] - wowS;
            float fwd = Read(ch[i], kk[i] * D + e);
            if(i == 0)
                allL = fwd;
            if(i == 1)
                allR = fwd;
            if(rev_on)
            {
                float base = (kk[i] - 1.f) * D + 2.f + e;
                float rv   = Read(ch[i], base + 2.f * rev_ph_ * D) * rw1
                           + Read(ch[i], base + 2.f * rp2 * D) * rw2;
                fwd = fwd + (rv - fwd) * revx_;
            }
            src[i] = fwd;
        }
        float DL = 0.f, DR = 0.f;
        for(int i = 0; i < kSrc; i++)
        {
            DL += gL_[i] * src[i];
            DR += gR_[i] * src[i];
        }

        /* TRAP FILTERS (style topology), crossfaded on style change */
        float yL = TopoProcess(topo_, 0, DL), yR = TopoProcess(topo_, 1, DR);
        if(style_xf_ < 1.f)
        {
            float oL = TopoProcess(prev_topo_, 0, DL);
            float oR = TopoProcess(prev_topo_, 1, DR);
            yL       = oL + (yL - oL) * style_xf_;
            yR       = oR + (yR - oR) * style_xf_;
        }

        /* HYSTERESIS: feeder compression of the echoes by the input
         * (forward only — 'lose hysterisis in reverse modes') */
        float hcL = fc_[0].Process(inL, hat_[0], hyst_);
        float hcR = fc_[1].Process(inR, hat_[1], hyst_);
        float preL = yL * (hcL + (1.f - hcL) * revx_);
        float preR = yR * (hcR + (1.f - hcR) * revx_);
        float oL   = dc_[0].Process(softStatic(preL));
        float oR   = dc_[1].Process(softStatic(preR));

        /* Hold bypasses the trap filters */
        oL = oL + (DL - oL) * hs_;
        oR = oR + (DR - oR) * hs_;

        /* FEEDBACK: forward = full loop; reverse = forward head 1 through
         * the '201' filters (raw in Hold) — gen's 'cheat' */
        float rfL = rev_hp_[0].HpWrong(rev_lp_[0].Lp(allL));
        float rfR = rev_hp_[1].HpWrong(rev_lp_[1].Lp(allR));
        rfL       = rfL + (allL - rfL) * hs_;
        rfR       = rfR + (allR - rfR) * hs_;
        float fsL = oL + (rfL - oL) * revx_;
        float fsR = oR + (rfR - oR) * revx_;
        /* THINNING (panel addition, not in Magnetic): every pass loses a
         * little low end and top, so repeats fade into a thinner tape
         * sound instead of piling up mud. Off in Hold (a loop must not
         * degrade). */
        float tL = thin_lp_[0].Lp(thin_hp_[0].Hp(fsL));
        float tR = thin_lp_[1].Lp(thin_hp_[1].Hp(fsR));
        fsL      = tL + (fsL - tL) * hs_;
        fsR      = tR + (fsR - tR) * hs_;
        fbL_      = Denorm(fsL * fbamp_ * clr_gain_);
        fbR_      = Denorm(fsR * fbamp_ * clr_gain_);

        outL = oL * clr_gain_;
        outR = oR * clr_gain_;
    }

    /** Wipe the whole tape (panel: double-tap B). Not in Magnetic. The
     *  echoes and the record path fade out over ~5 ms, the tape is zeroed
     *  kClrChunk samples per channel per sample (~0.34 s for all 4 MB, a
     *  small steady cost instead of one huge memset in the callback), and
     *  everything fades back in. Nothing is recorded while it runs. */
    void Clear()
    {
        if(clr_state_ == 0)
            clr_state_ = 1;
    }
    bool Clearing() const { return clr_state_ != 0; }

    /** loop phase 0..1 of head 1 (for LEDs / clock out) */
    float DelaySamps() const { return D_; }

  private:
    static constexpr int kSrc = 9;

    struct Topo
    {
        AllPole6  lp201, hp201, hp_old;
        PoleZero6 pz;
        Lores     lores;
        SallenKey sk_old, sk_dark1, sk_dark2;
    };

    /** gen feederCompression: 'expand (!) trap filter outputs' */
    struct FeederComp
    {
        float curr = 0.f;
        float Process(float x, float h0, float h1)
        {
            float c = x - curr;
            curr += (x > curr) ? c * h0 : c * h1;
            curr = Denorm(curr);
            return 1.f - curr * 0.5f;
        }
    };

    static float Denorm(float x) { return fabsf(x) < 1e-15f ? 0.f : x; }

    /** gen sat() for the LUT path: the LUT spans -4..4 and clamps */
    static float Sat(int nl, float x)
    {
        x = clampf(x, -4.f, 4.f);
        switch(nl)
        {
            case 1: return polysat(x);
            /* '1x' + cubic: agc/compen hack (gen 'special hack') */
            case 2: return cnl(x * 1.001152f) * 0.988553f;
            case 3: return parsat(x);
            default: return tnhLam(x);
        }
    }

    float TopoProcess(int tp, int c, float x)
    {
        Topo& t = topo_st_[c];
        switch(tp)
        {
            case 1: return t.lores.HpFlip(t.pz.Lp(x));
            case 2: return t.hp_old.HpWrong(t.sk_old.Process(x, 0) * 0.922571f);
            case 3:
            {
                float y0 = t.sk_dark1.Process(x, 0);
                float s  = t.sk_dark2.Process(y0 * 0.822243f, 1);
                return simpSat(s * 0.822243f) * 0.906776f;
            }
            default: return t.hp201.HpWrong(t.lp201.Lp(x));
        }
    }

    void ResetTopo(int tp)
    {
        for(int c = 0; c < 2; c++)
        {
            Topo& t = topo_st_[c];
            if(tp == 0)
            {
                t.lp201.y0 = t.hp201.y0 = 0.f;
            }
            else if(tp == 1)
            {
                t.pz.R    = 0.f;
                t.lores.ya = t.lores.yb = 0.f;
            }
            else if(tp == 2)
            {
                t.sk_old.ic1 = t.sk_old.ic2 = 0.f;
                t.hp_old.y0                 = 0.f;
            }
            else
            {
                t.sk_dark1.ic1 = t.sk_dark1.ic2 = 0.f;
                t.sk_dark2.ic1 = t.sk_dark2.ic2 = 0.f;
            }
        }
    }

    /** tape read 'off' samples behind the newest sample (Hermite) */
    float Read(int c, float off)
    {
        if(off < 2.f)
            off = 2.f;
        float        pos = (float)w_ - off;
        float        fl  = floorf(pos);
        int          i   = (int)fl;
        float        t   = pos - fl;
        const float* b   = tape_[c];
        return Hermite(b[(i - 1) & kTapeMask],
                       b[i & kTapeMask],
                       b[(i + 1) & kTapeMask],
                       b[(i + 2) & kTapeMask],
                       t);
    }

    /** gen 'matt's Mode Selectors', as per-source gain tables, including
     *  the hscale() rescaling Hold applies to the summed modes */
    /** Panel change: Magnetic's modes play some right-tape heads on the
     *  left output and vice versa (ping-pong). Move every such gain to the
     *  same head on the output's own tape channel, so the left output only
     *  ever hears the left tape (and its own feedback), same for right.
     *  kCh = the tape channel each source reads (ch[] in Process; TH3L and
     *  TH3R read the opposite tape in gen, hence 4 <-> 5). */
    static void DualMono(float* gL, float* gR)
    {
        static const int kCh[kSrc]   = {0, 1, 0, 1, 1, 0, 1, 0, 1};
        static const int kTwin[kSrc] = {1, 0, 3, 2, 5, 4, 7, 6, 5};
        float            l[kSrc] = {}, r[kSrc] = {};
        for(int i = 0; i < kSrc; i++)
        {
            l[kCh[i] == 0 ? i : kTwin[i]] += gL[i];
            r[kCh[i] == 1 ? i : kTwin[i]] += gR[i];
        }
        for(int i = 0; i < kSrc; i++)
        {
            gL[i] = l[i];
            gR[i] = r[i];
        }
    }

    static void ModeGains(int mode, bool hold, float* gL, float* gR)
    {
        for(int i = 0; i < kSrc; i++)
            gL[i] = gR[i] = 0.f;
        const float hA = hold ? 0.833333f : 1.f; /* hscale(1) */
        /* hscale(2): gen uses 1.25, which puts mode 11's left Hold loop at
         * 0.4 x (2 x 0.667 + 1) x 1.25 = 1.167 — the one Hold sum above
         * unity, so held loops in mode 11 crept up ~0.6 dB/s into the
         * limiter (host test). 1/0.9333 makes it unity like every other
         * mode. */
        const float hB = hold ? 1.0714286f : 1.f;
        const float hC = hold ? 0.909091f : 1.f; /* hscale(3) */
        switch(mode)
        {
            case 1:
            case 5: gL[0] = 1.f, gR[1] = 1.f; break;
            case 2:
                /* 'for matt': TH2R 404 samples early (not in Hold) */
                if(hold)
                    gL[3] = 1.f;
                else
                    gL[6] = 1.f;
                gR[2] = 1.f;
                break;
            case 3: gL[5] = 1.f, gR[4] = 1.f; break;
            case 4:
                gL[3] = gL[5] = 0.6f * hA;
                gR[2] = gR[4] = 0.6f * hA;
                break;
            case 6:
                gL[3] = 1.f;
                if(hold)
                    gR[2] = 1.f;
                else
                    gR[7] = 1.f; /* 'for fun': TH2L 404 samples late */
                break;
            case 7:
                gL[5] = 1.f;
                if(hold)
                    gR[4] = 1.f;
                else
                    gR[8] = 1.f; /* 'for pete' */
                break;
            case 8:
                gL[0] = gL[3] = 0.6f * hA;
                gR[1]         = 0.435f * hC;
                gR[2]         = 0.665f * hC;
                break;
            case 9:
                gL[3] = gL[5] = 0.6f * hA;
                gR[2]         = 0.435f * hC;
                gR[4]         = 0.665f * hC;
                break;
            case 10:
                gL[0] = gL[5] = 0.6f * hA;
                gR[1]         = 0.435f * hC;
                gR[4]         = 0.665f * hC;
                break;
            case 11:
                gL[0] = gL[3] = 0.4f * 0.666667f * hB;
                gL[5]         = 0.4f * hB;
                gR[1]         = 0.55f * 0.435f * hC * hC;
                gR[2]         = 0.55f * 0.665f * hC * hC;
                gR[4]         = 0.55f * hC;
                break;
            default: break; /* 12: reverb only, tape muted */
        }
    }

    // --- state ---------------------------------------------------------------
    float tape_[2][kTapeLen];
    int   w_ = 0;

    static constexpr int kMungeLen  = 1024;
    static constexpr int kMungeMask = kMungeLen - 1;
    static constexpr int kMunge1    = 660; /* gen 606 @ 44.1k */
    static constexpr int kMunge2    = 879; /* gen 808 @ 44.1k */
    float munge_[kMungeLen];
    int   mw_ = 0;

    float sr_ = 48000.f;
    int   blk_n_ = 0;
    float blk_k_ = 0.f;

    bool  hold_ = false, reverse_ = false;
    float hs_ = 0.f, revx_ = 0.f;
    float D_ = 12000.f, D_target_ = 12000.f;
    float fbamp_ = 0.f, fbamp_target_ = 0.f, holdatten_ = 1.f;
    float fbL_ = 0.f, fbR_ = 0.f;
    float char_ = 0.25f, hyst_ = 0.0002f, hat_[2] = {0.001f, 0.0002f};
    float doppel_agc_ = 1.f;

    int   topo_ = 0, prev_topo_ = 0, nl_ = 0, prev_nl_ = 0;
    float style_xf_ = 1.f;
    float rmul_ = 0.5f, rm0_ = 0.5f, freqatt_ = 1.f;
    float freqmult_[4] = {1.f, 0.72f, 1.f, 1.5f};
    Topo  topo_st_[2];
    AllPole6   rev_lp_[2], rev_hp_[2];
    AllPole6   thin_hp_[2], thin_lp_[2];
    static constexpr float kThinHpHz = 120.f;  /* loop low cut, per pass */
    static constexpr float kThinLpHz = 7000.f; /* loop high cut, per pass */
    FeederComp fc_[2];
    DcBlock    dc_[2];

    float gL_[kSrc] = {}, gR_[kSrc] = {}, gLt_[kSrc] = {}, gRt_[kSrc] = {};

    float wow_target_ = 0.f, wctrl_ = 0.f;
    float loop_ph_ = 0.f, reel_ph_ = 0.f, rev_ph_ = 0.f;

    int   clr_state_ = 0, clr_pos_ = 0;
    float clr_gain_  = 1.f;
    static constexpr int   kClrChunk = 32;          /* samples/ch/sample */
    static constexpr float kClrFade  = 1.f / 240.f; /* ~5 ms */
    static_assert(kTapeLen % kClrChunk == 0, "clear slices must tile the tape");

    static constexpr float kRevK   = 1.f / 1250.f; /* ~26 ms reverse fade */
    static constexpr float kGainK  = 1.f / 720.f;  /* ~15 ms mode morph */
    static constexpr float kStyleK = 1.f / 1440.f; /* 30 ms style crossfade */
};

} // namespace tarab
