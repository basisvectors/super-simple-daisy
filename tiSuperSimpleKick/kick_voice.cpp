/** kick_voice.cpp — a Battering-Ram-class kick drum
 *
 *  One sine, two envelopes, a drive stage. The design is a study of the
 *  Shakmat Battering Ram (see DESIGN.md); the thing it copies is the Ram's
 *  two-knob pitch envelope and the fact that it has NO noise generator:
 *
 *    CLICK = how far the pitch envelope sweeps (octaves)
 *    DEPTH = how long the pitch envelope takes to decay
 *
 *  With DEPTH at minimum the sine falls several octaves inside two cycles,
 *  and that *is* the click. With DEPTH up the same sweep is the 909 "pew".
 *  Two knobs, one envelope, so every combination still sounds like a kick.
 *
 *  SIGNAL PATH
 *    trigger -> (1 ms fade if still ringing) -> phase reset, env restart,
 *               velocity sampled
 *    pitch env  p(t) = exp(-t/DEPTH), bent toward sqrt(p) by SWEEP CURVE
 *               freq = f0 * 2^(CLICK_oct * p), clamped at kSweepPeakHz
 *    sine       -> amp env (PUNCH attack, exp DECAY, hold in gate mode)
 *               -> * velocity (the VEL->DRIVE share goes in here)
 *               -> DRIVE: fold (asymmetric multi-fold on the unit sine,
 *                  depth following sqrt(env), + tanh limiter) or clip
 *                  (pre-gain + soft-knee hard clip), blended, dry-mixed
 *                  AFTER the envelope so it reads as compression: the loud
 *                  start is flattened, the tail passes clean
 *               -> + noise TRANSIENT
 *               -> TONE one-pole lowpass -> 3rd-order HPF -> DC block
 *               -> * the rest of velocity * OUT TRIM -> clamp
 *
 *  PANEL (general print; knob numbers, every jack sums into its knob)
 *    base            hold LEFT (shape)       hold RIGHT (setup)
 *    1 DECAY         PUNCH (attack)          GATE MODE  (trig | gate)
 *    2 PITCH (voct)  FINE +-1 st             PITCH RANGE (2 | 5 oct)
 *    3 DEPTH         SWEEP CURVE             HPF off..120 Hz
 *    4 CLICK         TRANSIENT               ACCENT amount (gIn2)
 *    5 DRIVE         DRIVE BLEND fold..clip  VEL -> DRIVE
 *    6 LEVEL (vel)   TONE                    OUT TRIM
 */

#include "ti_voice.h"
#include "daisysp.h"
#include <new>
#include <math.h>
#include <stdint.h>

namespace ti
{
// --- tuning constants — the feel of the voice lives here -------------------
/* DECAY is the time to -60 dB (silence), which is how a kick's length is
 * heard; the 1/e time constant is that / 6.9. A "350 ms" kick that still
 * rings at half a second is not a 350 ms kick. */
static const float kDecayMin   = 0.06f; /* seconds to silence */
static const float kDecayMax   = 5.f;   /* "long sub-bass drums" */
static const float kDecayToTau = 1.f / 6.9078f;
static const float kDepthMin   = 0.0015f; /* pitch env decay */
static const float kDepthMax   = 0.25f;
static const float kClickOct   = 5.f;  /* sweep span at CLICK max, squared taper */
static const float kSweepPeakHz = 6000.f; /* the sweep never whistles past this */

static const float kAttackMin  = 0.0002f;
static const float kAttackMax  = 0.015f;
static const float kRetrigFade = 0.001f; /* fade-out before a retrigger */
static const float kEnvFloor   = 1e-5f;
static const float kDuckThresh = 0.03f; /* -30 dB: gate-out "still ringing" */

/* PITCH knob spans, in semitones, centred on C2 (the V/OCT base note) */
static const float kRangeSmall = 24.f; /* C1..C3, the Ram's default */
static const float kRangeLarge = 60.f; /* C0..C5, the Ram's menu option */
static const float kFineSt     = 1.f;

/* FOLD, stage 1: an asymmetric sine wavefolder on the UNIT sine, before the
 * envelope, used IN PARALLEL with the clean sine:
 *
 *     f = sin(a*(s + b)),   a = pi/2 * g
 *     h = f - sin(a*b)*J0(a) - 2*J1(a)*cos(a*b)*s       (harmonics only)
 *     y = s + amount * h
 *
 *  - Why parallel: a plain folder's own fundamental is 2*J1(a)*cos(a*b),
 *    which swings through zero as the fold deepens, so at some DRIVE
 *    settings the 49 Hz all but vanished (measured: harmonics 50 dB over
 *    the fundamental). Here the fundamental always comes from the clean
 *    sine and the folder contributes only harmonics, so DRIVE adds bite and
 *    can never take the weight away.
 *  - The two subtracted terms are the folder's exact DC and fundamental for
 *    s = sin(t): sin(a(sin t + b)) = sin(a sin t)cos(ab) + cos(a sin t)sin(ab)
 *    with the Jacobi-Anger expansions of each part.
 *
 *  - g is the fold gain. g = 1 just rounds the sine; every +2 adds about one
 *    more fold. It follows sqrt(envelope), so folding fades more slowly than
 *    the volume does and the BODY of the hit keeps its harmonics. The first
 *    version folded after the envelope, so folding stopped within ~40 ms and
 *    the body was a bare 49 Hz sine: 0% of its energy above the fundamental,
 *    which is exactly what disappears under a bassline.
 *  - b is a DC bias, so the fold is asymmetric and makes EVEN harmonics. The
 *    2nd (the octave, ~100 Hz) is the one that reads on small speakers and
 *    through a busy mix.
 *  - sin(a*b)*J0(a) is the exact mean of sin(a*(sin(t) + b)) over a cycle,
 *    so the bias adds no DC at any fold depth (J0 = Bessel, from a table).
 * Stage 2 is the tanh limiter with makeup, after the envelope — that part is
 * the "compression" and is unchanged. */
static const float kFoldSpan   = 5.f;   /* g at the peak = 1 + span * drive */
static const float kFoldBias   = 0.45f; /* b = bias * drive */
static const float kHarmAmt    = 2.0f;  /* harmonics added = amt * drive */
static const float kAliasHz    = 20000.f; /* cap a so a * f stays under this */
static const float kHalfPi     = 1.5707963f;
static const int   kJ0Size     = 256;
static const float kJ0Max      = 16.f;  /* a never exceeds pi/2 * (1 + span) */
static const float kDcHz       = 5.f;   /* DC blocker corner */
static const float kFoldLimMin = 1.f;
static const float kFoldLimSpan = 2.f;
static const float kDriveFull  = 0.25f; /* knob travel until the dry mix is gone */

/* CLIP pre-gain, cubic taper: 10 o'clock is ~x3, 2 o'clock ~x11, max x31.
 * Squared had the sine flat-topped for the whole note by 10 o'clock. */
static const float kClipGainMax = 30.f;
static const float kKneeLo      = 0.75f; /* soft-knee hard clip */

static const float kToneMin = 300.f;
static const float kToneMax = 20000.f;
static const float kHpfMin  = 20.f;
static const float kHpfMax  = 120.f;
static const float kHpfOff  = 0.08f; /* bottom of the HPF knob = bypass */

static const float kTransDecay = 0.004f; /* s */
static const float kTransGain  = 0.5f;
static const float kTransHp    = 0.15f;  /* one-pole HP coefficient on the burst */

static const float kTrimMinDb = -12.f;
static const float kOutGain   = 0.85f;

/** Multiplicative decay coefficient reaching 1/e in t seconds. */
static inline float DecayCoef(float t, float sr)
{
    if(t < 0.00005f)
        return 0.f;
    return expf(-1.f / (t * sr));
}

/** Hard clip at +-1 with a quadratic knee from kKneeLo: continuous value
 *  and slope at both ends of the knee. A bare clip gains nothing and
 *  aliases harder. */
static inline float KneeClip(float y)
{
    float a = y < 0.f ? -y : y;
    if(a <= kKneeLo)
        return y;
    const float w = (1.f - kKneeLo) * 2.f; /* knee width */
    float       u = a - kKneeLo;
    float       v;
    if(u >= w)
        v = 1.f;
    else
        v = kKneeLo + u - (u * u) / (2.f * w);
    return y < 0.f ? -v : v;
}

/** Output safety: untouched below 0.75, then a tanh shoulder that approaches
 *  +-1 without ever reaching a corner. Peaks of 1.3-1.5 (the 30 Hz HPF's
 *  overshoot on a heavily driven, squared-off hit) round off smoothly. */
static inline float SoftLimit(float y)
{
    float a = y < 0.f ? -y : y;
    if(a <= kKneeLo)
        return y;
    const float w = 1.f - kKneeLo;
    float       v = kKneeLo + w * tanhf((a - kKneeLo) / w);
    return y < 0.f ? -v : v;
}

class KickVoice : public Voice
{
  public:
    void Init(float sr) override
    {
        sr_       = sr;
        sr_recip_ = 1.f / sr;
        rng_      = 0x2545F491u;

        dc_r_ = expf(-6.2831853f * kDcHz / sr);
        dc_x_ = dc_y_ = 0.f;
        /* Jn(a) = 1/pi * integral_0^pi cos(n t - a sin t) dt, midpoint rule */
        for(int i = 0; i <= kJ0Size; i++)
        {
            float  a  = kJ0Max * i / kJ0Size;
            double c0 = 0.0, c1 = 0.0;
            for(int j = 0; j < 128; j++)
            {
                double t = 3.14159265358979 * (j + 0.5) / 128.0;
                c0 += cos(a * sin(t));
                c1 += cos(t - a * sin(t));
            }
            j0_[i] = (float)(c0 / 128.0);
            j1_[i] = (float)(c1 / 128.0);
        }
        hp_lp_ = 0.f;
        tone_lp_ = 0.f;
        SetHpf(30.f);
        hpf_on_ = false;
        hp1_y_ = hp1_x_ = 0.f;
        bq_x1_ = bq_x2_ = bq_y1_ = bq_y2_ = 0.f;

        stage_ = IDLE;
        amp_   = 0.f;
        fade_  = 1.f;
        ph_    = 0.f;
        p_     = 0.f;
        trans_ = 0.f;

        f0_        = 48.f;
        click_oct_ = 1.f;
        p_coef_    = DecayCoef(0.025f, sr);
        curve_     = 0.f;
        att_step_  = 1.f / (0.0005f * sr);
        dec_coef_  = DecayCoef(0.6f * kDecayToTau, sr);
        fade_step_ = 1.f / (kRetrigFade * sr);
        gate_mode_ = false;
        gate_      = false;

        drive_      = 0.4f;
        blend_      = 0.f;
        accent_amt_ = 0.5f;
        vel_drive_  = 0.5f;
        trans_amt_  = 0.f;
        tone_a_     = 1.f;
        trim_       = 1.f;
        level_      = 0.8f;

        vel_ = 0.8f;
        pend_vel_ = 0.8f;
        pend_accent_ = false;
        pending_ = false;
        hit_drive_ = drive_;
        pre_ = post_ = 1.f;
    }

    void Defaults(int layer, float* out) const override
    {
        if(layer == LAYER_BASE)
        {
            /* a techno kick: ~48 Hz, 600 ms to silence, one-octave sweep,
             * some fold. (The boot slot reads the pots as they sit, so these
             * only matter if the base layer is re-entered from elsewhere.) */
            out[K_MIX]  = UnmapExp(0.6f, kDecayMin, kDecayMax);
            out[K_TIME] = (31.f - 24.f) / kRangeSmall; /* G1 ~ 49 Hz */
            out[K_FBK]  = UnmapExp(0.025f, kDepthMin, kDepthMax);
            out[K_VERB] = 0.45f; /* ~1 octave */
            out[K_SIZE] = 0.4f;
            out[K_LPF]  = 0.8f;
        }
        else if(layer == LAYER_SHIFT)
        {
            out[K_MIX]  = UnmapExp(0.0005f, kAttackMin, kAttackMax);
            out[K_TIME] = 0.5f; /* fine: centre */
            out[K_FBK]  = 0.f;  /* pure exponential sweep, as the Ram */
            out[K_VERB] = 0.f;  /* no noise transient */
            out[K_SIZE] = 0.f;  /* fold */
            out[K_LPF]  = UnmapExp(8000.f, kToneMin, kToneMax);
        }
        else
        {
            out[K_MIX]  = 0.f;   /* trigger mode */
            out[K_TIME] = 0.f;   /* 2 octaves */
            out[K_FBK]  = 0.f;   /* HPF off */
            out[K_VERB] = 0.5f;  /* accent */
            out[K_SIZE] = 0.5f;  /* half of velocity into the drive */
            out[K_LPF]  = 1.f;   /* 0 dB */
        }
    }

    int VoctChannel() const override { return K_TIME; }

    bool DuckGate() const override { return amp_ > kDuckThresh; }

    void SetControls(const Ctl& c) override
    {
        // ---- setup layer first: it changes how the base layer reads --------
        gate_mode_   = c.alt2[K_MIX] >= 0.5f;
        float range  = c.alt2[K_TIME] >= 0.5f ? kRangeLarge : kRangeSmall;
        float hpf    = c.alt2[K_FBK];
        hpf_on_      = hpf > kHpfOff;
        if(hpf_on_)
            SetHpf(MapExp((hpf - kHpfOff) / (1.f - kHpfOff), kHpfMin, kHpfMax));
        accent_amt_  = c.alt2[K_VERB];
        vel_drive_   = c.alt2[K_SIZE];
        trim_        = powf(10.f, MapLin(c.alt2[K_LPF], kTrimMinDb, 0.f) / 20.f);

        // ---- pitch ----------------------------------------------------------
        float fine = MapLin(c.alt[K_TIME], -kFineSt, kFineSt);
        float semi = (c.p[K_TIME] - 0.5f) * range;
        f0_        = daisysp::mtof(c.note + semi + fine);

        // ---- base layer -----------------------------------------------------
        dec_coef_ = DecayCoef(MapExp(c.p[K_MIX], kDecayMin, kDecayMax) * kDecayToTau, sr_);
        p_coef_   = DecayCoef(MapExp(c.p[K_FBK], kDepthMin, kDepthMax), sr_);

        /* squared: the bottom half of the knob is 0..1.25 oct (tonal sweeps),
         * the top half runs out to five octaves (clicks) */
        float ck   = Clamp01f(c.p[K_VERB]);
        click_oct_ = ck * ck * kClickOct;

        drive_ = Clamp01f(c.p[K_SIZE]);
        level_ = Clamp01f(c.p[K_LPF]); /* knob = floor, jack 6 adds on top */

        // ---- shape layer ----------------------------------------------------
        att_step_ = 1.f / (MapExp(c.alt[K_MIX], kAttackMin, kAttackMax) * sr_);
        curve_    = Clamp01f(c.alt[K_FBK]);
        trans_amt_ = Clamp01f(c.alt[K_VERB]);
        blend_    = Clamp01f(c.alt[K_SIZE]);
        float fc  = MapExp(c.alt[K_LPF], kToneMin, kToneMax);
        tone_a_   = 1.f - expf(-6.2831853f * fc * sr_recip_);
        if(tone_a_ > 1.f)
            tone_a_ = 1.f;

        // ---- gate -----------------------------------------------------------
        gate_ = c.gate;
        if(c.gate_on)
        {
            /* velocity is sampled at the hit, never followed, so CV moving
             * between hits can't warble a tail that's already ringing */
            pend_vel_    = level_;
            pend_accent_ = c.accent;
            if(stage_ != IDLE && amp_ > 0.05f)
            {
                stage_   = FADE; /* 1 ms to silence, then restart */
                pending_ = true;
            }
            else
                StartHit();
        }
    }

    void Process(float& out_l, float& out_r) override
    {
        // ---- amplitude envelope ---------------------------------------------
        switch(stage_)
        {
            case FADE:
                /* the fade is a separate OUTPUT gain, applied after the
                 * drive: fading the envelope into a hard clipper does
                 * nothing until the last few samples, then steps */
                amp_ *= dec_coef_;
                fade_ -= fade_step_;
                if(fade_ <= 0.f)
                {
                    fade_ = 0.f;
                    if(pending_)
                        StartHit();
                    else
                    {
                        stage_ = IDLE;
                        amp_   = 0.f;
                    }
                }
                break;
            case ATTACK:
                amp_ += att_step_;
                if(amp_ >= 1.f)
                {
                    amp_   = 1.f;
                    stage_ = (gate_mode_ && gate_) ? HOLD : DECAY;
                }
                break;
            case HOLD:
                if(!gate_)
                    stage_ = DECAY;
                break;
            case DECAY:
                amp_ *= dec_coef_;
                if(amp_ < kEnvFloor)
                {
                    amp_   = 0.f;
                    stage_ = IDLE;
                }
                break;
            default: break;
        }

        float x = 0.f;
        if(stage_ != IDLE)
        {
            // ---- pitch envelope and sine ------------------------------------
            p_ *= p_coef_;
            float pe = p_;
            if(curve_ > 0.001f)
                pe += curve_ * (sqrtf(p_) - p_); /* slower initial drop */
            float f = f0_ * exp2f(click_oct_ * pe);
            if(f > kSweepPeakHz)
                f = kSweepPeakHz;
            ph_ += f * sr_recip_;
            ph_ -= floorf(ph_);
            float s = sinf(ph_ * TWOPI_F);
            float e = amp_ * pre_;
            x       = s * e;

            // ---- drive, after the envelope ----------------------------------
            if(hit_drive_ > 0.001f)
            {
                float d  = hit_drive_;
                float dd = d * d;
                /* fold: asymmetric folder on the unit sine, depth following
                 * sqrt(envelope), harmonics only, added to the clean sine;
                 * then the envelope; then the limiter */
                float g = 1.f + kFoldSpan * d * sqrtf(e > 0.f ? e : 0.f);
                float a = kHalfPi * g;
                /* during the click sweep, fold harmonics of a kHz sine would
                 * wrap past Nyquist: cap the depth by the current frequency */
                float amax = kAliasHz / f;
                if(a > amax)
                    a = amax > kHalfPi ? amax : kHalfPi;
                float b   = kFoldBias * d;
                float ab  = a * b;
                float j0, j1;
                Bessel(a, j0, j1);
                float h  = sinf(a * (s + b)) - sinf(ab) * j0
                          - 2.f * j1 * cosf(ab) * s;
                float fy = s + kHarmAmt * d * h;
                float lim  = kFoldLimMin + kFoldLimSpan * d;
                float fold = tanhf(fy * e * lim) * lim_makeup_;
                /* clip: gain into a soft-knee hard clip */
                float clip = KneeClip(x * (1.f + dd * d * kClipGainMax));
                float wet  = fold + blend_ * (clip - fold);
                float mix  = d / kDriveFull;
                if(mix > 1.f)
                    mix = 1.f;
                x += mix * (wet - x);
            }

            // ---- noise transient --------------------------------------------
            if(trans_ > 0.0005f)
            {
                float n = Rand();
                hp_lp_ += kTransHp * (n - hp_lp_);
                x += (n - hp_lp_) * trans_ * trans_amt_ * kTransGain;
                trans_ *= trans_coef_;
            }
        }

        /* retrigger fade: after the drive (fading INTO a clipper steps), but
         * BEFORE the filters, so their state has drained by the time the
         * next hit starts. With the fade on the output instead, the tone
         * lowpass handed the old hit straight back at full level. */
        x *= fade_;

        // ---- tone, HPF, DC -------------------------------------------------
        tone_lp_ += tone_a_ * (x - tone_lp_);
        x = tone_lp_;
        if(hpf_on_)
            x = Hpf3(x);
        /* DC blocker with a real 5 Hz corner. daisysp::DcBlock has a fixed
         * 0.99 pole whatever the sample rate: at 96 kHz that is a ~150 Hz
         * high-pass, and it was taking 10 dB off a 49 Hz fundamental. */
        float dc = x - dc_x_ + dc_r_ * dc_y_;
        dc_x_    = x;
        dc_y_    = dc;
        x        = dc;

        x *= post_ * trim_ * kOutGain;
        /* safety: with the full fundamental back (see the DC blocker), the
         * HPF's overshoot on a driven attack can pass full scale, and a bare
         * clamp there clicks */
        out_l = out_r = SoftLimit(x);
    }

  private:
    enum Stage
    {
        IDLE,
        FADE,
        ATTACK,
        HOLD,
        DECAY
    };

    /** The actual start of a hit: everything that must line up on sample
     *  one. Called straight from the trigger, or after the retrigger fade. */
    void StartHit()
    {
        pending_ = false;
        vel_     = pend_vel_;
        float d  = drive_;
        if(pend_accent_)
        {
            vel_ = 1.f;
            d += accent_amt_;
        }
        hit_drive_  = Clamp01f(d);
        float lim   = kFoldLimMin + kFoldLimSpan * hit_drive_;
        lim_makeup_ = 1.f / tanhf(lim);

        /* VEL->DRIVE: that share of the velocity scales the signal INTO the
         * shaper (soft hits stay cleaner, like hitting an analog stage
         * softer); the rest is plain output level. Product is always vel. */
        pre_  = 1.f + vel_drive_ * (vel_ - 1.f);
        post_ = pre_ > 0.001f ? vel_ / pre_ : 0.f;

        ph_    = 0.f; /* identical waveform start on every hit */
        p_     = 1.f;
        amp_   = 0.f;
        fade_  = 1.f;
        stage_ = ATTACK;
        trans_ = 1.f;
        trans_coef_ = DecayCoef(kTransDecay, sr_);
    }

    /** 3rd-order Butterworth high-pass: one-pole cascaded with a biquad
     *  (Q = 1 for the second-order section). RBJ coefficients. */
    void SetHpf(float fc)
    {
        float w  = 6.2831853f * fc * sr_recip_;
        /* one-pole */
        float a  = expf(-w);
        hp1_a_   = a;
        /* biquad, Q = 1 */
        float cw = cosf(w), sw = sinf(w);
        float al = sw / 2.f;
        float a0 = 1.f + al;
        bq_b0_   = (1.f + cw) / 2.f / a0;
        bq_b1_   = -(1.f + cw) / a0;
        bq_b2_   = bq_b0_;
        bq_a1_   = -2.f * cw / a0;
        bq_a2_   = (1.f - al) / a0;
    }

    inline float Hpf3(float x)
    {
        float y1 = hp1_a_ * (hp1_y_ + x - hp1_x_);
        hp1_x_   = x;
        hp1_y_   = y1;
        float y = bq_b0_ * y1 + bq_b1_ * bq_x1_ + bq_b2_ * bq_x2_
                  - bq_a1_ * bq_y1_ - bq_a2_ * bq_y2_;
        bq_x2_ = bq_x1_;
        bq_x1_ = y1;
        bq_y2_ = bq_y1_;
        bq_y1_ = y;
        return y;
    }

    inline float Rand()
    {
        rng_ = rng_ * 1664525u + 1013904223u;
        return (float)(int32_t)rng_ * 4.656613e-10f;
    }

    /** Bessel J0 and J1, linear interpolation over [0, kJ0Max] */
    inline void Bessel(float a, float& j0, float& j1) const
    {
        float f = a * (kJ0Size / kJ0Max);
        if(f >= kJ0Size)
        {
            j0 = j0_[kJ0Size];
            j1 = j1_[kJ0Size];
            return;
        }
        int   i = (int)f;
        float t = f - i;
        j0      = j0_[i] + t * (j0_[i + 1] - j0_[i]);
        j1      = j1_[i] + t * (j1_[i + 1] - j1_[i]);
    }

    float j0_[kJ0Size + 1], j1_[kJ0Size + 1];
    float dc_r_, dc_x_, dc_y_;

    float    sr_, sr_recip_;
    uint32_t rng_;

    Stage stage_;
    float amp_, fade_, ph_, p_, trans_, trans_coef_;
    float f0_, click_oct_, p_coef_, curve_;
    float att_step_, dec_coef_, fade_step_;
    bool  gate_mode_, gate_;

    float drive_, blend_, accent_amt_, vel_drive_, trans_amt_;
    float tone_a_, tone_lp_, hp_lp_, trim_, level_;

    float vel_, pend_vel_, hit_drive_, lim_makeup_, pre_, post_;
    bool  pend_accent_, pending_;

    bool  hpf_on_;
    float hp1_a_, hp1_x_, hp1_y_;
    float bq_b0_, bq_b1_, bq_b2_, bq_a1_, bq_a2_;
    float bq_x1_, bq_x2_, bq_y1_, bq_y2_;
};

static_assert(sizeof(KickVoice) <= kKickVoiceBytes,
              "KickVoice outgrew its arena: raise kKickVoiceBytes in ti_voice.h");

Voice* CreateKickVoice(void* mem, size_t bytes)
{
    if(bytes < sizeof(KickVoice))
        return nullptr;
    return new(mem) KickVoice();
}

} // namespace ti
