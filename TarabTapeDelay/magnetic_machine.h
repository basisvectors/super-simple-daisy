/** magnetic_machine.h — the whole Magnetic signal path, platform-free
 *
 *  Wires the gen~ blocks the way Magnetic's Max patch does (DeviceDSP +
 *  AudioRoutingSystem in its default 'Parallel' reverb routing):
 *
 *     in -> PreAmps --dry------------------------------------+
 *              |                                             |
 *              +-wet--+-------> TAPE (+ hiss 'toEcho') --+    |
 *              |      |                                  |    v
 *              |      +-------> SPRING (+ 'toSpring') ---+-> OutputStage -> out
 *              |                                          (echo/reverb levels,
 *     FlutterSource -> tape heads + hiss wobble            width, shelves,
 *     NoiseSource   -> tape input + spring input           mix, final sat)
 *
 *  Also holds the Max-side message maths that turns the device's dials
 *  into gen~ params (wow from Wow x Character, hysteresis from Intensity x
 *  Character, freqatten / holdatten from the Repeat time, noise & flutter
 *  profile from Style x Mode, echo trim above 100 % Intensity).
 *
 *  The firmware and tools/host_render.cpp both drive this class.
 */
#pragma once

#include "magnetic_dsp.h"
#include "magnetic_io.h"
#include "magnetic_mechanics.h"
#include "magnetic_spring.h"
#include "magnetic_tape.h"

namespace tarab
{
/** Panel-level parameters, in Magnetic's own units */
struct MachineParams
{
    float mix       = 0.5f;      /**< Mix 0..1 */
    float delay_ms  = 250.f;     /**< Repeat Rate (head 1) */
    float intensity = 0.615385f; /**< 0..1, 1 = 130 % (0.769 = 100 %) */
    float reverb    = 1.f;       /**< reverb level, linear (1 = 0 dB) */
    int   mode      = 5;         /**< Mode Selector 1..12 */
    int   style     = STYLE_201;
    float input     = 1.f;       /**< Input 0..2 (100 % = 1) */
    float wow       = 0.25f;     /**< Wow dial 0..1 */
    float character = 0.25f;     /**< Character 0..1 */
    float noise     = 50.f;      /**< Noise dial 0..100 */
    float bass_db   = 0.f;
    float filter    = 0.5f; /**< DJ filter 0..1, 0.5 = off (panel addition) */
    float width     = 1.f; /**< 1 = L/R kept apart (Magnetic: 0.5 blends) */
    bool  cross     = false; /**< Magnetic's L/R head swaps; false = dual mono */
    int   spring    = SPRING_DUB;
    bool  hold      = false;
    bool  reverse   = false;
};

class MagneticMachine
{
  public:
    /** tape must point at a MagneticTape living in SDRAM (it's ~4 MB) */
    void Init(float sr, MagneticTape* tape)
    {
        sr_   = sr;
        tape_ = tape;
        tape_->Init(sr);
        pre_.Init(sr);
        out_.Init(sr);
        flut_.Init(sr);
        noise_.Init(sr);
        spring_.Init(sr);
    }

    void SetParams(const MachineParams& p, int n)
    {
        p_ = p;
        const float r01 = clampf((p.delay_ms - 10.f) / 990.f, 0.f, 1.f);
        const float is  = clampf(p.intensity, 0.f, 1.f);
        const float c   = clampf(p.character, 0.f, 1.f);

        /* --- tape ------------------------------------------------------ */
        TapeParams tp;
        tp.delay_ms  = p.delay_ms;
        tp.intensity = is;
        tp.character = c;
        /* megaWow: (Wow x f(Character))^2 */
        float cm = ((clampf(sqrtf(c), 0.25f, 1.f) - 0.25f) * 1.32f) + 0.005f;
        float wv = p.wow * cm;
        tp.wow   = wv * wv;
        /* hysteresis as a function of Character & Intensity, not in '201' */
        if(p.style == STYLE_201)
            tp.hysteresis = 0.0002f;
        else
        {
            float is2 = is * is, c2 = c * c;
            float h0  = clampf((1.f - is2) * (c2 * 0.69f + 0.29f) - is2 * 0.14f, 0.f, 1.f);
            float h2  = h0 * h0;
            tp.hysteresis = clampf(h2 * h2, 0.00001f, 0.70999f);
        }
        /* freqScale: longer repeats are darker ('201' only), and Hold
         * loses a little per pass at very short repeats */
        tp.freqatten = (1.f - r01 * r01) * 0.534f + 0.501f;
        tp.holdatten = clampf(r01, 0.f, 0.343212f) * 0.014564f + 0.995f;
        tp.mode      = p.mode;
        tp.style     = p.style;
        tp.hold      = p.hold;
        tp.reverse   = p.reverse;
        tp.cross     = p.cross;
        tape_->SetParams(tp, n);

        /* --- noise & flutter profiles (NoiseAndWowProfiles) -------------- */
        bool with_rvb = p.mode >= 5;
        int  nsel     = p.style == STYLE_DARK ? 6 : p.style * 2 + (with_rvb ? 1 : 0);
        static const int kFsel[7] = {0, 0, 1, 1, 2, 2, 2};
        noise_.SetProfile(nsel);
        noise_.SetParams(p.noise, c, r01, p.delay_ms);
        flut_.SetParams(kFsel[nsel], r01, p.wow);

        /* --- routing matrix ------------------------------------------- */
        float eg = (p.mode == 12) ? 0.f : 1.f;
        if(is > 0.769231f) /* attenuate Echo above 100 % so the final
                            * saturator isn't overblown */
            eg *= 1.f + (is - 0.769231f) / (1.f - 0.769231f) * (0.666642f - 1.f);
        echo_t_   = eg;
        rvb_t_    = with_rvb ? p.reverb * 0.562341f : 0.f;
        static const float kRampMs[NUM_STYLES] = {12.f, 80.f, 121.f, 162.f};
        ramp_k_ = 1.f / (kRampMs[p.style] * 0.001f * sr_ * 0.33f);
        spring_.SetType(p.spring);

        /* --- in/out stages -------------------------------------------- */
        float bass_hz = 26.f + 40.f * fmaxf(p.input - 1.f, 0.f);
        pre_.SetParams(p.input, c, bass_hz);
        out_.SetParams(p.mix,
                       p.width,
                       c,
                       p.bass_db,
                       p.filter,
                       is,
                       p.style == STYLE_OLD || p.style == STYLE_DARK);
    }

    void Process(float inL, float inR, float& outL, float& outR)
    {
        float in[2] = {inL, inR}, dry[2], wet[2];
        pre_.Process(in, dry, wet);

        float flutter   = flut_.Process();
        float to_spring = 0.f;
        float to_echo   = noise_.Process(flutter, to_spring);

        float eL, eR;
        tape_->Process(wet[0] + to_echo, wet[1] + to_echo, flutter, eL, eR);

        echo_g_ += (echo_t_ - echo_g_) * ramp_k_;
        rvb_g_ += (rvb_t_ - rvb_g_) * ramp_k_;
        eL *= echo_g_;
        eR *= echo_g_;

        /* SERIES (panel change): the spring hears the input AND the
         * echoes, input -> tape -> spring -> out. In Magnetic it sat in
         * parallel and only heard the input, so the repeats were dry. */
        float rL, rR;
        spring_.Process(wet[0] + eL + to_spring, wet[1] + eR + to_spring, rL, rR);

        float mixed[2] = {eL + rL * rvb_g_, eR + rR * rvb_g_};
        float o[2];
        out_.Process(dry, mixed, o);
        outL = o[0];
        outR = o[1];
    }

    float DelaySamps() const { return tape_->DelaySamps(); }

    /** empty the tape loop and the springs (panel: double-tap B) */
    void Clear()
    {
        tape_->Clear();
        spring_.Clear();
    }
    bool Clearing() const { return tape_->Clearing(); }

  private:
    float         sr_   = 48000.f;
    MagneticTape* tape_ = nullptr;
    MachineParams p_;
    PreAmps       pre_;
    OutputStage   out_;
    FlutterSource flut_;
    NoiseSource   noise_;
    SpringTank    spring_;
    float         echo_g_ = 0.f, echo_t_ = 1.f, rvb_g_ = 0.f, rvb_t_ = 0.f;
    float         ramp_k_ = 0.001f;
};

} // namespace tarab
