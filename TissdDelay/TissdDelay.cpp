/** TissdDelay.cpp — modeled tape delay + space reverb for the tissd module
 *
 *  Port of tape-delay-daisysm/TapeDelay to the 6-knob tissd panel, with the
 *  tape model deepened toward the original gen~ 'Magnetic' code and the old
 *  firmware's bugs fixed (see tape_engine.h header for the full list).
 *
 *  SIGNAL FLOW (as requested):
 *      audio in -> [delay  | MIX knob: 0 = fully dry, 1 = fully echoed]
 *               -> [reverb | VERB knob: 0 = fully dry, 1 = fully wet]
 *      both at 0 -> pure dry passthrough.
 *
 *  PANEL
 *  -----
 *  Knobs:  MIX  = delay dry/wet        TIME = delay time / clock divider
 *          FBK  = feedback (to 120%)   VERB = reverb dry/wet
 *          SIZE = reverb size (full = huge)   LPF = tape loop tone
 *  CV ins: one per knob, summed with the knob (bipolar, clamped 0..1)
 *  Gates:  clk_in = 4 PPQN clock sync   freeze_gate = STUTTER (while high)
 *          clk_out = pulse at delay period (10% duty)
 *  LEDs:   time   = blinks at delay period (inverted duty in reverse)
 *          freeze = fast blink while stuttering, otherwise shows shimmer
 *  Buttons: a (hold) = feedback SWELL — dub-style: loop jumps to ~100%
 *             with a unity record path while the input keeps writing, so
 *             phrases layer into a growing, saturating loop; release
 *             glides back to the FBK knob
 *           b (tap)  = reverb mode: plate <-> shimmer
 *           b (hold) = reverse toggle, on release (kept from the previous
 *                      panel map)
 *           b (hold) + turn SIZE = reverb stereo cross-blend: knob min =
 *                      L/R reverbs fully independent (boot default), max =
 *                      both reverbs hear L+R. No tap/hold action fires, and
 *                      the reverb size stays put until SIZE is moved again
 *
 *  STUTTER (freeze-gate jack): while the gate is high the tape halts and
 *  the last [delay time] of material loops. TIME knob = slice length AND
 *  repeat rate (they're the same thing). Internal clock: slice = the time
 *  value in ms (10 ms buzz .. 5 s loop). External clock: the divided time
 *  is a musical phrase length — hold the gate and it repeats like a
 *  looper, Microcosm-style. De-clicked: the loop plays through dual
 *  sin^2-windowed heads (splice hidden at zero gain), engage/release are
 *  short crossfades; ducking stays live, so stutters sit under fresh
 *  playing.
 *
 *  TAPE MODEL (port of gen~ 'Magnetic', simplified to one character)
 *    record:  input + feedback -> envelope-driven tnhLam tape saturation
 *    play:    hermite read + wow/flutter -> '201' LP/'wrong'-HP trap filters
 *             -> hysteresis ducking -> soft limit -> DC block -> feedback
 *    freeze:  input muted, loop locked at 0.9995 — stable by construction
 *    reverse: two sin^2-windowed heads read the tape backward — instant on
 */

#include "daisysp.h"
#include "../tissd.h"
#include "tape_engine.h"
#include <new> /* placement new */

// ---------------------------------------------------------------------------
// POST-EFFECT SLOT — the swappable end-of-chain processor.
// Any class implementing tissd::PostEffect works here (see post_effect.h
// for the contract + a minimal template).
//
// IMPORTANT: objects living in SDRAM cannot be normal globals — their
// constructors would write to SDRAM before main() starts the SDRAM
// controller (hard fault at boot: no LEDs, no audio). So we reserve raw
// bytes here (no constructor = nothing touches memory at boot) and
// placement-new the objects in main() AFTER panel.Init().
//
// To swap effects: change the #include + FxType below (2 lines).
// ---------------------------------------------------------------------------
#include "space_reverb.h"
using FxType = tissd::SpaceReverb; /* <- your effect class */
alignas(8) unsigned char DSY_SDRAM_BSS fx_raw[sizeof(FxType)];
tissd::PostEffect* fx = nullptr;   /* constructed in main() */

using namespace daisy;
using namespace daisysp;
using namespace tissd;

Tissd panel;

/* tape engine: same raw-bytes + placement-new treatment as the fx slot */
alignas(8) unsigned char DSY_SDRAM_BSS tape_raw[sizeof(TapeEngine)];
TapeEngine* tape = nullptr;

float g_sr = 48000.f;

// --- state -----------------------------------------------------------------
bool     reverse      = false;
bool     shimmer      = false;
bool     b_down       = false; /* button B currently held */
bool     b_long       = false; /* button B held >= 500ms (reverse on release) */
bool     b_shifted    = false; /* SIZE turned while B held -> blend edit */
float    b_ref_knob   = 0.f;   /* SIZE knob position when B went down */
float    rev_size     = 0.5f;  /* reverb size sent to the fx slot */
float    rev_blend    = 0.f;   /* reverb L/R cross-blend: 0 = independent */
bool     size_parked  = false; /* size held after a blend edit until SIZE
                                * is moved again */
float    size_park_knob = 0.f;
bool     stutter_armed = false; /* gate seen low at least once since boot */
bool     is_clocked   = false;
uint32_t sample_clock = 0;    /* running sample count (clock timebase) */
uint32_t last_clock_tick = 0; /* in samples */
float    tick_samps   = 6000.f; /* jitter-averaged clock tick interval */
float    clock_quarter_ms = 500.f;
float    delay_ms     = 500.f;
bool     time_held    = false; /* clock lost: delay time parked until the
                                * TIME knob is moved */
float    hold_knob    = 0.f;   /* TIME knob position when the clock was lost */
float    led_phase = 0.f;

/* TIME steadiness. The delay time is very steep at the long end of the knob
 * (~12 ms per 0.001 of travel near 5 s), so ADC noise that is inaudible on
 * short delays keeps nudging a long delay around — and a moving delay time IS
 * pitch wobble. The reading is smoothed and then run through a backlash
 * (dead zone that follows the knob), so at rest the delay time is exactly
 * still while real knob/CV moves still track continuously. */
constexpr float kTimeSmoothSec = 0.02f;  /* reading smoother, seconds */
constexpr float kTimeBacklash  = 0.003f; /* dead zone, fraction of travel */
constexpr float kClockHyst     = 0.002f; /* ignore tempo changes below 0.2% */
constexpr float kGateDebounceMs = 3.f;   /* freeze_gate must hold a level
                                          * this long to count */
constexpr float kKnobPickup    = 0.02f;  /* knob travel that releases a
                                          * parked (clock-lost) delay time */

// --- helpers (ported from old TapeDelay.cpp) --------------------------------
float MapLog(float input, float min_freq, float max_freq)
{
    input = fclamp(input, 0.f, 1.f);
    return min_freq * powf(max_freq / min_freq, input);
}

/** Maps TIME knob to a musical divisor of the clocked quarter note */
float GetClockDivisor(float knob_position)
{
    static const float divisors[] = {
        1.0f / 8.0f,  // 0: 1/32
        1.0f / 6.0f,  // 1: 1/16 triplet
        1.0f / 4.0f,  // 2: 1/16
        3.0f / 8.0f,  // 3: 1/16 dotted
        1.0f / 3.0f,  // 4: 1/8 triplet
        1.0f / 2.0f,  // 5: 1/8
        3.0f / 4.0f,  // 6: 1/8 dotted
        2.0f / 3.0f,  // 7: 1/4 triplet
        1.0f,         // 8: 1/4
        3.0f / 2.0f,  // 9: 1/4 dotted
        4.0f / 3.0f,  // 10: 1/2 triplet
        2.0f,         // 11: 1/2
        3.0f,         // 12: 1/2 dotted
        4.0f,         // 13: 1 bar
        6.0f,         // 14: 1 bar dotted
        8.0f,         // 15: 2 bars
        12.0f,        // 16: 3 bars
        16.0f         // 17: 4 bars
    };
    static const int num_divisors = sizeof(divisors) / sizeof(divisors[0]);

    knob_position = fclamp(knob_position, 0.f, 1.f);
    float index   = knob_position * (num_divisors - 1);
    int   idx     = (int)index;
    float frac    = index - idx;
    if(idx >= num_divisors - 1)
        return divisors[num_divisors - 1];
    return divisors[idx] * powf(divisors[idx + 1] / divisors[idx], frac);
}

// --- audio ------------------------------------------------------------------
void AudioCallback(AudioHandle::InputBuffer  in,
                   AudioHandle::OutputBuffer out,
                   size_t                    size)
{
    panel.ProcessControls();
    uint32_t now = System::GetNow();

    // buttons & gates:
    //   A held       = feedback swell (momentary dub freeze)
    //   B tap        = reverb mode: plate <-> shimmer
    //   B held 500ms = reverse toggle, on release
    //   freeze gate  = stutter, while high
    //   B held + SIZE turned = reverb stereo cross-blend (no tap/hold action)
    static float size_knob_s = 0.f;
    fonepole(size_knob_s,
             panel.Knob(SIZE),
             (float)size / (kTimeSmoothSec * g_sr));
    if(panel.button_b.RisingEdge())
    {
        b_down     = true;
        b_long     = false;
        b_shifted  = false;
        b_ref_knob = size_knob_s;
    }
    if(b_down)
    {
        if(panel.button_b.TimeHeldMs() >= 500.f)
            b_long = true;
        if(!b_shifted && fabsf(size_knob_s - b_ref_knob) > kKnobPickup)
            b_shifted = true;
        if(b_shifted)
            rev_blend = size_knob_s;
    }
    if(panel.button_b.FallingEdge())
    {
        /* tap/hold act on release, and only if SIZE wasn't turned */
        if(!b_shifted)
        {
            if(b_long)
                reverse = !reverse;
            else
                shimmer = !shimmer;
        }
        else
        {
            /* the knob now sits at the blend amount: keep the reverb size
             * where it was until SIZE is actually moved again */
            size_parked    = true;
            size_park_knob = size_knob_s;
        }
        b_down = false;
    }
    if(size_parked && fabsf(size_knob_s - size_park_knob) > kKnobPickup)
        size_parked = false;
    if(!b_down && !size_parked)
        rev_size = panel.Value(SIZE);
    /* stutter gate arming: the gate must be seen LOW at least once since
     * boot before stutter can engage. A floating, stuck-high, or inverted
     * freeze jack can then never halt the tape silently — while the gate
     * is (wrongly) high the module stays a normal delay+reverb instead of
     * going mute. A real gate idles low, so this arms within one block. */
    bool gate_raw = panel.FreezeGate();
    if(!gate_raw)
        stutter_armed = true;
    /* debounce: the gate pin is read raw, and a single-block glitch (noise
     * on an unpatched jack, crosstalk from clk_out) used to halt the tape
     * for 4 samples — a click on the wet path that the feedback then
     * recorded and repeated as crackle. The gate must now hold its new
     * level for kGateDebounceMs before stutter engages or releases. */
    static bool     gate_db  = false;
    static uint32_t gate_cnt = 0;
    if(gate_raw != gate_db)
    {
        gate_cnt += size;
        if(gate_cnt >= (uint32_t)(kGateDebounceMs * 0.001f * g_sr))
        {
            gate_db  = gate_raw;
            gate_cnt = 0;
        }
    }
    else
        gate_cnt = 0;
    bool stutter = stutter_armed && gate_db;

    // TIME reading: smoothed + backlash so it sits dead still at rest (see
    // kTimeBacklash). knob_s is the knob alone, for the clock-lost pickup.
    static float time_s = 0.f, time_bl = 0.f, knob_s = 0.f;
    float        ctl_k  = (float)size / (kTimeSmoothSec * g_sr);
    fonepole(time_s, panel.Value(TIME), ctl_k);
    fonepole(knob_s, panel.Knob(TIME), ctl_k);
    time_bl = fclamp(time_bl, time_s - kTimeBacklash, time_s + kTimeBacklash);
    float time_v
        = fclamp((time_bl - kTimeBacklash) / (1.f - 2.f * kTimeBacklash),
                 0.f,
                 1.f);

    // clock sync (4 PPQN): quarter note = 4x the tick interval. Timed in
    // samples (the ms timer's 1 ms steps were a ~1% tempo jitter, which a
    // long divided delay turns into pitch blips), ticks at a steady tempo
    // are averaged, and sub-0.2% tempo changes are ignored.
    sample_clock += size;
    if(panel.ClkInTrig())
    {
        float interval = (float)(sample_clock - last_clock_tick);
        if(interval > 0.010f * g_sr && interval < 1.5f * g_sr)
        {
            if(is_clocked && fabsf(interval - tick_samps) < 0.05f * tick_samps)
                tick_samps += 0.125f * (interval - tick_samps);
            else
                tick_samps = interval; /* new tempo: follow at once */
            float quarter_ms = tick_samps * 4000.f / g_sr;
            if(!is_clocked
               || fabsf(quarter_ms - clock_quarter_ms)
                      > kClockHyst * clock_quarter_ms)
                clock_quarter_ms = quarter_ms;
            is_clocked = true;
            time_held  = false;
        }
        last_clock_tick = sample_clock;
    }
    // clock lost (unplugged/stopped for 2 s): park the delay time where it
    // is, and remember where the knob was
    if(is_clocked && sample_clock - last_clock_tick > (uint32_t)(2.f * g_sr))
    {
        is_clocked = false;
        time_held  = true;
        hold_knob  = knob_s;
    }
    // ...and only hand the time back to the knob once it is actually moved
    if(time_held && fabsf(knob_s - hold_knob) > kKnobPickup)
        time_held = false;

    // delay time: clock divider when clocked, 10ms..5s (pow 2.5) when free,
    // unchanged while parked after a lost clock
    if(is_clocked)
        delay_ms = clock_quarter_ms * GetClockDivisor(time_v);
    else if(!time_held)
        delay_ms = 10.f + powf(time_v, 2.5f) * 4990.f;
    delay_ms          = fclamp(delay_ms, 10.f, 4950.f);
    float delay_samps = delay_ms * 0.001f * g_sr;

    // LPF knob -> loop tone; gen 'freqatten': longer delays are darker
    float tNorm   = delay_samps / (float)kTapeMaxSamps;
    float freqatt = (1.f - tNorm * tNorm) * 0.534f + 0.501f;
    float cutoff  = MapLog(panel.Value(LPF), 400.f, 18000.f) * freqatt;

    tape->SetDelaySamps(delay_samps);
    tape->SetFeedback(panel.Value(FBK));
    tape->SetCutoff(cutoff);
    tape->SetSwell(panel.button_a.Pressed());
    tape->SetStutter(stutter);
    tape->SetReverse(reverse);
    fx->SetParam(rev_size);
    fx->SetAlt(shimmer);
    fx->SetShiftParam(rev_blend);

    float mix  = panel.Value(MIX);
    float verb = panel.Value(VERB);

    static float mix_s = 0.f, verb_s = 0.f;
    for(size_t i = 0; i < size; i++)
    {
        fonepole(mix_s, mix, 0.002f);
        fonepole(verb_s, verb, 0.002f);

        float wetL, wetR;
        tape->Process(in[0][i], in[1][i], wetL, wetR);

        // delay dry/wet -> post effect (chain order per request)
        float preL = in[0][i] * (1.f - mix_s) + wetL * mix_s;
        float preR = in[1][i] * (1.f - mix_s) + wetR * mix_s;

        float fxL, fxR;
        fx->Process(preL, preR, fxL, fxR); // always 100% wet

        // VERB knob: universal dry/wet for whatever sits in the slot
        out[0][i] = preL * (1.f - verb_s) + fxL * verb_s;
        out[1][i] = preR * (1.f - verb_s) + fxR * verb_s;
    }

    // tempo phase: LED + clk_out mirror the delay period
    led_phase += (float)size / delay_samps;
    if(led_phase >= 1.f)
        led_phase -= 1.f;
    panel.SetLedTime(led_phase < (reverse ? 0.9f : 0.1f)); // inverted in reverse
    // state LED: fast blink while stuttering, otherwise shimmer indicator
    panel.SetLedFreeze(stutter ? ((now >> 6) & 1) : shimmer);
    panel.SetClkOut(led_phase < 0.1f);
}

int main(void)
{
    panel.Init();

    // power-on hello: both LEDs flash twice = "yes, it's alive"
    for(int i = 0; i < 2; i++)
    {
        panel.SetLedTime(true);
        panel.SetLedFreeze(true);
        System::Delay(120);
        panel.SetLedTime(false);
        panel.SetLedFreeze(false);
        System::Delay(120);
    }

    g_sr = panel.hw.AudioSampleRate();

    /* SDRAM is up now (panel.Init did it) — construct the engines into the
     * raw SDRAM bytes reserved above */
    tape = new (tape_raw) TapeEngine();
    fx   = new (fx_raw) FxType();
    tape->Init(g_sr);
    fx->Init(g_sr);
    panel.StartAudio(AudioCallback);
    while(1)
    {
        // everything happens in the audio callback
    }
}
