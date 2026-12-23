/** mode_perc.cpp — MODE 3 (STATE led BLINKING): FM percussion voice
 *
 *  Tuned for heavy FM kicks first, with hats still reachable at the other end
 *  of the same knobs.
 *
 *  WHY THIS IS PHASE MODULATION, NOT FREQUENCY MODULATION
 *  -----------------------------------------------------
 *  The first version computed `carrierFreq = f + mod * index * f * 0.5` and
 *  clamped the result at zero. Two things were wrong with that. The deviation
 *  reached six times the carrier frequency, so the carrier spent most of each
 *  cycle clamped at DC — a hard discontinuity that buzzes instead of folding
 *  into sidebands. And because the deviation was scaled by the CARRIER rather
 *  than the modulator, the real FM index came out as index/(2*ratio), so
 *  turning RATIO changed the brightness as a side effect.
 *
 *  Phase modulation has neither problem: the phase offset is bounded by
 *  construction, nothing can go negative-frequency, and the index is the peak
 *  phase deviation in radians, independent of ratio. Index 0.5-2 is kick
 *  territory; 4+ goes metallic. The knob is squared so the bottom half of its
 *  travel is the useful kick range.
 *
 *  WHAT MAKES THE KICK A KICK
 *  --------------------------
 *  FM DECAY. The modulator has its own envelope, so the FM is loud for the
 *  first few tens of milliseconds and then gone, leaving a clean sine body to
 *  ring out. Without it the modulator runs flat-out for the whole note and you
 *  get a buzz with no fundamental, which is what the first version did. SUB
 *  adds an unswept sine at the base frequency underneath, which is how layered
 *  kicks get their weight — the swept FM supplies the punch, the sub supplies
 *  the floor.
 *
 *  SIGNAL PATH
 *    pitch env (exp) -> carrier and modulator frequency
 *    modulator sine * index * FM env    -> carrier phase   = body
 *    + unswept sine at base freq        * SUB
 *    + coloured noise                   * NOISE, on its own longer envelope
 *    + white burst                      * CLICK, ~1.5 ms
 *      -> drive (pre-filter, so TONE can tame the harmonics it adds)
 *      -> TONE: lowpass for the first half of the knob, then lp->bp->hp
 *      -> stereo phaser -> velocity -> soft clip
 *
 *  PANEL — MODE 3
 *  --------------
 *  base layer          hold LEFT (A)          hold RIGHT (B)
 *    MIX   DECAY 10ms..2s  PITCH DECAY 3..300ms  TUNE      -24..+12 st
 *    TIME  FM RATIO (det)  PITCH AMT 0..2 oct    FM DECAY  3ms..1 s
 *    FBK   FM INDEX        DRIVE                 SUB
 *    VERB  NOISE level     NOISE COLOUR          AMP CURVE snappy..soft
 *    SIZE  LEVEL/velocity  PHASER depth          CLICK
 *    LPF   TONE            PHASER RATE           TONE Q
 *
 *  jacks: clk_in = TRIGGER, time cv = V/OCT, rsize cv = velocity, every other
 *  cv jack sums into its own knob.
 */

#include "ti_voice.h"
#include "ti_noise.h"
#include "daisysp.h"
#include <new>
#include <math.h>
#include <stdint.h>

namespace ti
{
// --- tuning constants — the feel of the voice lives here -------------------
static const float kDecayMin    = 0.01f; /* seconds — this IS the body length */
static const float kDecayMax    = 2.f;
static const float kNoiseDecRat = 1.4f;  /* noise rings on past the body */
static const float kAttack      = 0.001f;

static const float kIndexMax    = 10.f;  /* peak phase deviation, radians */
static const float kFmDecMin    = 0.003f;
static const float kFmDecMax    = 1.f;

static const float kToneMin     = 120.f; /* Hz */
static const float kToneMax     = 14000.f;
static const float kToneQMin    = 0.1f;
static const float kToneQMax    = 0.85f;
/* TONE stays a PURE LOWPASS for the first half of its travel. The old version
 * started crossfading toward bandpass immediately, so its default of 0.3 was
 * already 60% bandpass at ~500 Hz — which removes a kick's fundamental. Only
 * the top half morphs, and it goes through bandpass rather than straight to
 * highpass because a plain low/high crossfade cancels into a notch. */
static const float kToneLpEnd   = 0.5f;
static const float kToneBpAt    = 0.75f;

static const float kPitchDecMin = 0.003f;
static const float kPitchDecMax = 0.3f;
static const float kPitchOctMax = 2.f; /* was 4 — a kick wants well under one */

static const float kTuneLo      = -24.f; /* semitones around the V/OCT note */
static const float kTuneHi      = 12.f;
static const float kSubMax      = 1.f;
static const float kClickDec    = 0.0015f;
static const float kClickGain   = 0.7f;
static const float kCurveSnap   = -30.f; /* AdEnv curve: hard exponential */
static const float kCurveSoft   = -0.5f; /* nearly linear */
static const float kBodyGain    = 0.7f;
static const float kDriveMax    = 24.f;

static const float kPhaseRateMin  = 0.05f; /* Hz */
static const float kPhaseRateMax  = 8.f;
static const float kPhaseSpread   = 1.13f; /* R LFO runs slightly faster */
static const float kPhaseDepth    = 0.7f;
static const float kPhaseFeedback = 0.35f;
static const int   kPhasePoles    = 4;

/* Notch centres, spread over the band. daisysp's own Phaser wrapper parks all
 * of its stages on one frequency (and carries 8 stages whether or not you use
 * them — 77 kB each), so we drive PhaserEngine directly: four stages per side
 * at different centres is both a proper multi-notch sweep and half the RAM. */
static const float kPhaseCentre[kPhasePoles] = {200.f, 420.f, 900.f, 1900.f};

/* RATIO is detented. A kick almost always wants exactly 1 or 2, and those are
 * impossible to land on with a continuous pot. */
static const float kRatios[]
    = {0.5f, 1.f, 1.5f, 2.f, 2.5f, 3.f, 4.f, 5.f, 6.f, 8.f, 11.f};
static const int kNumRatios = sizeof(kRatios) / sizeof(kRatios[0]);

/** Multiplicative decay coefficient reaching 1/e in t seconds. */
static inline float DecayCoef(float t, float sr)
{
    if(t < 0.0002f)
        return 0.f;
    return expf(-1.f / (t * sr));
}

class PercVoice : public Voice
{
  public:
    void Init(float sr) override
    {
        sr_      = sr;
        sr_recip_ = 1.f / sr;
        nyq_     = 0.45f * sr;

        noise_.Init();
        rng_ = 0x1234567u;

        tone_.Init(sr);
        tone_.SetRes(0.25f);

        for(int ch = 0; ch < 2; ch++)
            for(int i = 0; i < kPhasePoles; i++)
            {
                phase_[ch][i].Init(sr);
                phase_[ch][i].SetFreq(kPhaseCentre[i]);
                phase_[ch][i].SetFeedback(kPhaseFeedback);
                phase_[ch][i].SetLfoDepth(kPhaseDepth);
            }

        noise_env_.Init(sr);
        noise_env_.SetTime(daisysp::ADENV_SEG_ATTACK, kAttack);
        noise_env_.SetMax(1.f);
        noise_env_.SetMin(0.f);
        noise_env_.SetCurve(-20.f);

        body_env_.Init(sr);
        body_env_.SetTime(daisysp::ADENV_SEG_ATTACK, kAttack);
        body_env_.SetMax(1.f);
        body_env_.SetMin(0.f);
        body_env_.SetCurve(-20.f);

        car_ph_ = mod_ph_ = sub_ph_ = 0.f;
        base_freq_  = 43.7f;
        ratio_      = 1.f;
        index_      = 1.2f;
        noise_amt_  = 0.f;
        body_mix_   = 1.f;
        noise_mix_  = 0.f;
        noise_col_  = 0.5f;
        tone_morph_ = 0.2f;
        drive_mix_  = 0.f;
        drive_gain_ = 1.f;
        drive_comp_ = 1.f;
        phase_mix_  = 0.f;
        pitch_oct_  = 0.8f;
        pitch_v_    = 0.f;
        pitch_coef_ = DecayCoef(0.045f, sr);
        fm_v_       = 0.f;
        fm_coef_    = DecayCoef(0.035f, sr);
        click_v_    = 0.f;
        click_coef_ = DecayCoef(kClickDec, sr);
        click_amt_  = 0.f;
        sub_amt_    = 0.5f;
        level_      = 0.8f;
        vel_        = 0.8f;
    }

    void Defaults(int layer, float* out) const override
    {
        if(layer == LAYER_BASE)
        {
            /* these defaults are a usable heavy kick as they stand */
            out[K_MIX]  = UnmapExp(0.3f, kDecayMin, kDecayMax); /* 300 ms */
            out[K_TIME] = 0.14f; /* ratio 1:1 */
            out[K_FBK]  = 0.35f; /* index ~1.2 — punchy, still tonal */
            out[K_VERB] = 0.f;   /* no noise */
            out[K_SIZE] = 0.8f;  /* level */
            out[K_LPF]  = 0.2f;  /* lowpass ~310 Hz */
        }
        else if(layer == LAYER_SHIFT)
        {
            out[K_MIX]  = UnmapExp(0.045f, kPitchDecMin, kPitchDecMax);
            out[K_TIME] = 0.4f;  /* pitch sweep ~0.8 octave */
            out[K_FBK]  = 0.2f;  /* a little drive for weight */
            out[K_VERB] = 0.5f;  /* pink */
            out[K_SIZE] = 0.f;   /* phaser off */
            out[K_LPF]  = 0.3f;  /* phaser rate */
        }
        else
        {
            /* tuned down to 44 Hz: with nothing in the V/OCT jack the base
             * note is C2 (65 Hz), which is high for a kick fundamental */
            out[K_MIX]  = (-7.f - kTuneLo) / (kTuneHi - kTuneLo);
            out[K_TIME] = UnmapExp(0.035f, kFmDecMin, kFmDecMax);
            out[K_FBK]  = 0.5f;  /* sub */
            out[K_VERB] = 0.3f;  /* amp curve — fairly snappy */
            out[K_SIZE] = 0.15f; /* click */
            out[K_LPF]  = 0.25f; /* tone Q */
        }
    }

    int VoctChannel() const override { return K_TIME; }

    void SetControls(const Ctl& c) override
    {
        // ---- pitch --------------------------------------------------------
        float tune = MapLin(c.alt2[K_MIX], kTuneLo, kTuneHi);
        base_freq_ = daisysp::mtof(c.note + tune);

        // ---- base layer ---------------------------------------------------
        float decay = MapExp(c.p[K_MIX], kDecayMin, kDecayMax);
        body_env_.SetTime(daisysp::ADENV_SEG_DECAY, decay);
        noise_env_.SetTime(daisysp::ADENV_SEG_DECAY, decay * kNoiseDecRat);

        int ri = (int)(Clamp01f(c.p[K_TIME]) * (kNumRatios - 0.001f));
        ratio_ = kRatios[ri];

        /* squared taper: the bottom half of the knob is index 0..2.5, which is
         * where every usable kick lives */
        float ix = Clamp01f(c.p[K_FBK]);
        index_   = ix * ix * kIndexMax;

        /* constant-power crossfade, not linear: a linear blend leaves both
         * sources at half amplitude in the middle of the knob, which is
         * exactly where snares live */
        noise_amt_ = c.p[K_VERB];
        body_mix_  = sqrtf(1.f - noise_amt_);
        noise_mix_ = sqrtf(noise_amt_);
        level_     = c.p[K_SIZE];

        tone_morph_ = c.p[K_LPF];
        tone_.SetFreq(MapExp(tone_morph_, kToneMin, kToneMax));
        tone_.SetRes(MapLin(c.alt2[K_LPF], kToneQMin, kToneQMax));

        // ---- shift layer --------------------------------------------------
        pitch_coef_ = DecayCoef(MapExp(c.alt[K_MIX], kPitchDecMin, kPitchDecMax), sr_);
        pitch_oct_  = c.alt[K_TIME] * kPitchOctMax;

        float d     = c.alt[K_FBK];
        drive_mix_  = d;
        drive_gain_ = 1.f + d * d * kDriveMax;
        drive_comp_ = 0.9f / tanhf(drive_gain_ * 0.4f);

        noise_col_ = c.alt[K_VERB];

        phase_mix_    = c.alt[K_SIZE];
        float ph_rate = MapExp(c.alt[K_LPF], kPhaseRateMin, kPhaseRateMax);
        for(int i = 0; i < kPhasePoles; i++)
        {
            phase_[0][i].SetLfoFreq(ph_rate);
            phase_[1][i].SetLfoFreq(ph_rate * kPhaseSpread);
        }

        // ---- second shift layer -------------------------------------------
        fm_coef_   = DecayCoef(MapExp(c.alt2[K_TIME], kFmDecMin, kFmDecMax), sr_);
        sub_amt_   = c.alt2[K_FBK] * kSubMax;
        float crv  = MapLin(c.alt2[K_VERB], kCurveSnap, kCurveSoft);
        body_env_.SetCurve(crv);
        noise_env_.SetCurve(crv);
        click_amt_ = c.alt2[K_SIZE];

        // ---- trigger ------------------------------------------------------
        if(c.gate_on)
        {
            /* velocity is sampled at the hit, so CV moving between hits can't
             * warble a tail that's already ringing */
            vel_     = level_;
            pitch_v_ = 1.f;
            fm_v_    = 1.f;
            click_v_ = 1.f;
            body_env_.Trigger();
            noise_env_.Trigger();
        }
    }

    void Process(float& out_l, float& out_r) override
    {
        float be = body_env_.Process();
        float ne = noise_env_.Process();

        pitch_v_ *= pitch_coef_;
        fm_v_ *= fm_coef_;
        click_v_ *= click_coef_;

        // ---- FM body, as phase modulation ---------------------------------
        float f = base_freq_ * powf(2.f, pitch_oct_ * pitch_v_);

        float mf = f * ratio_;
        if(mf > nyq_) /* a modulator above Nyquist aliases into the phase */
            mf = nyq_;
        mod_ph_ += mf * sr_recip_;
        mod_ph_ -= floorf(mod_ph_);
        float mo = sinf(mod_ph_ * TWOPI_F);

        car_ph_ += f * sr_recip_;
        car_ph_ -= floorf(car_ph_);
        float body = sinf(car_ph_ * TWOPI_F + mo * index_ * fm_v_);

        /* the sub does NOT follow the pitch sweep — it's the steady floor the
         * swept punch sits on top of */
        sub_ph_ += base_freq_ * sr_recip_;
        sub_ph_ -= floorf(sub_ph_);
        float sub = sinf(sub_ph_ * TWOPI_F);

        float x = (body + sub * sub_amt_) * kBodyGain * be * body_mix_
                  + noise_.Process(noise_col_) * ne * noise_mix_;

        if(click_amt_ > 0.001f)
            x += Rand() * click_amt_ * kClickGain * click_v_;

        // ---- drive, ahead of the filter so TONE can tame it ---------------
        if(drive_mix_ > 0.001f)
        {
            float wet = tanhf(x * drive_gain_) * drive_comp_;
            x += drive_mix_ * (wet - x);
        }

        // ---- tone: lowpass, then lowpass -> bandpass -> highpass ----------
        tone_.Process(x);
        if(tone_morph_ <= kToneLpEnd)
        {
            x = tone_.Low();
        }
        else if(tone_morph_ <= kToneBpAt)
        {
            float t = (tone_morph_ - kToneLpEnd) / (kToneBpAt - kToneLpEnd);
            x       = tone_.Low() + t * (tone_.Band() - tone_.Low());
        }
        else
        {
            float t = (tone_morph_ - kToneBpAt) / (1.f - kToneBpAt);
            x       = tone_.Band() + t * (tone_.High() - tone_.Band());
        }

        // ---- stereo phaser ------------------------------------------------
        float l = x, r = x;
        if(phase_mix_ > 0.001f)
        {
            /* the stages run in parallel and each returns (in + allpass) * 0.5,
             * so normalise by the stage count or it comes back 4x as loud */
            const float pg = 1.f / (float)kPhasePoles;
            float       pl = 0.f, pr = 0.f;
            for(int i = 0; i < kPhasePoles; i++)
            {
                pl += phase_[0][i].Process(x);
                pr += phase_[1][i].Process(x);
            }
            l += phase_mix_ * (pl * pg - l);
            r += phase_mix_ * (pr * pg - r);
        }

        /* soft clip: heavy settings would otherwise clip digitally, and a
         * little saturation is part of what makes a kick feel solid */
        out_l = tanhf(l * vel_);
        out_r = tanhf(r * vel_);
    }

  private:
    /** Cheap white noise for the click transient — not worth a second
     *  ColourNoise just for a 1.5 ms burst. */
    inline float Rand()
    {
        rng_ = rng_ * 1664525u + 1013904223u;
        return (float)(int32_t)rng_ * 4.656613e-10f;
    }

    ColourNoise           noise_;
    daisysp::Svf          tone_;
    daisysp::PhaserEngine phase_[2][kPhasePoles];
    daisysp::AdEnv        body_env_, noise_env_;

    float    sr_, sr_recip_, nyq_;
    float    car_ph_, mod_ph_, sub_ph_;
    float    base_freq_, ratio_, index_;
    float    noise_amt_, body_mix_, noise_mix_, noise_col_;
    float    tone_morph_;
    float    drive_mix_, drive_gain_, drive_comp_;
    float    phase_mix_;
    float    pitch_oct_, pitch_v_, pitch_coef_;
    float    fm_v_, fm_coef_;
    float    click_v_, click_coef_, click_amt_;
    float    sub_amt_;
    float    level_, vel_;
    uint32_t rng_;
};

Voice* CreatePercVoice(void* mem, size_t bytes)
{
    if(bytes < sizeof(PercVoice))
        return nullptr;
    return new(mem) PercVoice();
}

} // namespace ti
