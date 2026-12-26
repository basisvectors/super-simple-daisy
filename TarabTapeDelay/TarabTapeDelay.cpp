/** TarabTapeDelay.cpp — Tarab Tape Delay for the tissd (Super Simple Delay) PCB
 *
 *  A port of Magnetic (the Max for Live Space Echo model, MIT) to the
 *  6-knob tissd panel. DSP lives in the magnetic_*.h headers; this file is
 *  only the panel: knobs, two layers, buttons, gates, clock and LEDs.
 *
 *  PANEL (delay print labels)          hold B + knob (shift layer)
 *  -------------------------------     -------------------------------
 *  MIX   Mix (dry/wet)                 Input drive 0..200 %   (noon 100 %)
 *  TIME  Repeat Rate 10 ms..2.5 s      Wow & Flutter          (25 %)
 *        or clock division
 *  FBK   Feedback: decays up to 85 %,  Character              (25 %)
 *        runs away above (any Style/Mode)
 *  VERB  Reverb level (off..+15 dB)    Tape noise / hiss      (50 %)
 *  SIZE  MODE SELECTOR 5..12           Style: Lo-Fi/201/Old/Dark (201)
 *        8 detents: 5-11 heads + spring, 12 spring only
 *        (Magnetic's 1-4 = 5,6,7,9 without spring: use VERB at 0)
 *  LPF   DJ filter: left = low-pass,   Bass -15..+15 dB       (noon 0)
 *        right = high-pass, noon off
 *
 *  Every base knob has its CV jack (summed, clamped). Shift values are
 *  knob-only. Knobs never jump when you switch layers: a parked value
 *  waits until its knob is moved (or already agrees with it).
 *
 *  Button A  tap       Hold on/off (latched — the infinite tape loop)
 *            press+hold Hold while held (momentary; >400 ms)
 *  Button B  tap       Reverse on/off
 *            double-tap CLEAR: empties the tape loop and the springs (a
 *                      reset for built-up feedback; ~0.35 s, state LED on)
 *            hold+turn shift layer (above); no tap action fires
 *            hold 0.8 s, release: Spring type Dub > Dark > Metal > Shiny
 *                      (state LED goes solid when it's armed)
 *  clk_in     4 PPQN clock: TIME becomes a division of the quarter note
 *  freeze_gate Hold while high (must be seen low once after boot)
 *  clk_out    pulse at the head-1 repeat period
 *  LED time   blinks at the repeat period (inverted in reverse)
 *  LED state  on = Hold. Fast flicker while B is held. Counts out the
 *             spring type / style (1-4 blinks) when changed, and winks on
 *             every Mode Selector click.
 */

#include <new>
#include "daisysp.h"
#include "../tissd.h"
#include "magnetic_machine.h"

using namespace daisy;
using namespace tissd;
using namespace tarab;
using daisysp::fclamp; /* not the whole namespace: DcBlock etc. would clash */
using daisysp::fonepole;

Tissd panel;

/* Set to 1 to print the audio CPU load over USB serial once a second
 * (open the Daisy's USB port in any serial monitor). Off by default. */
#define TARAB_CPU_LOG 0
#if TARAB_CPU_LOG
CpuLoadMeter cpu;
#endif

/* the tape (~4 MB) lives in SDRAM: raw bytes + placement-new in main(),
 * because SDRAM isn't running when global constructors execute */
alignas(8) unsigned char DSY_SDRAM_BSS tape_raw[sizeof(MagneticTape)];
MagneticTape*   tape = nullptr;
MagneticMachine machine; /* everything else: internal SRAM */

float g_sr = 48000.f;

// ---------------------------------------------------------------------------
// two-layer soft-takeover knob bank
// ---------------------------------------------------------------------------
enum Layer
{
    LAYER_BASE = 0,
    LAYER_SHIFT
};

struct KnobBank
{
    static constexpr float kCatch = 0.02f; /* travel needed to take over */
    static constexpr float kAgree = 0.01f; /* or: already this close */

    float v[2][NUM_PARAMS];
    bool  armed[2][NUM_PARAMS];
    float ref[2][NUM_PARAMS];
    int   layer  = LAYER_BASE;
    bool  primed = false;

    void Init(const float* shift_defaults)
    {
        for(int p = 0; p < NUM_PARAMS; p++)
        {
            v[LAYER_BASE][p]      = 0.f;
            v[LAYER_SHIFT][p]     = shift_defaults[p];
            armed[LAYER_BASE][p]  = false;
            armed[LAYER_SHIFT][p] = false;
        }
    }

    /** returns true if any knob of the active layer was taken over this
     *  block (used to tell a B 'tap' from a B 'shift') */
    bool Process(const float* knob, int new_layer)
    {
        if(!primed)
        {
            for(int p = 0; p < NUM_PARAMS; p++)
            {
                v[LAYER_BASE][p]     = knob[p];
                armed[LAYER_BASE][p] = true;
            }
            primed = true;
        }
        if(new_layer != layer)
        {
            layer = new_layer;
            for(int p = 0; p < NUM_PARAMS; p++)
            {
                armed[layer][p] = false;
                ref[layer][p]   = knob[p];
            }
        }
        bool took = false;
        for(int p = 0; p < NUM_PARAMS; p++)
        {
            bool moved = fabsf(knob[p] - ref[layer][p]) > kCatch;
            took |= moved;
            if(!armed[layer][p] && (moved || fabsf(knob[p] - v[layer][p]) < kAgree))
                armed[layer][p] = true;
            if(armed[layer][p])
                v[layer][p] = knob[p];
        }
        return took;
    }
};

/* shift defaults = Magnetic's own defaults */
const float kShiftDefaults[NUM_PARAMS] = {
    0.5f,   /* MIX  -> Input 100 % */
    0.25f,  /* TIME -> Wow 25 % */
    0.25f,  /* FBK  -> Character 25 % */
    0.5f,   /* VERB -> Noise 50 % */
    0.375f, /* SIZE -> Style '201' */
    0.5f,   /* LPF  -> Bass 0 dB */
};

KnobBank bank;

/* FEEDBACK KNOB SCALING (panel addition). Magnetic's Intensity runs to
 * 130 %, and where the loop tips into endless, growing repeats depends on
 * Style, Mode and Character: anywhere from 51 % to 96 % of the knob. Here
 * the knob is rescaled so 0..85 % always decays (tails get longer and
 * longer towards 85 %) and only the last 15 % runs away, the same on every
 * setting. kTip = intensity where a quiet tail neither grows nor decays,
 * measured on the host (300 ms, Character 25 %, loop thinning on, dual
 * mono, the louder channel; 1.0 = never tips, even at
 * Magnetic's 130 %),
 * per Style (Lo-Fi, 201, Old, Dark: the STYLE_ order) and Mode 5..12. Character moves every
 * entry by the same factor (~1.06 at 0 %, 0.83 at 100 %). */
constexpr float kTip[4][8] = {
    /*  5      6      7      8      9      10     11     12 */
    {0.688f, 0.706f, 0.716f, 0.580f, 0.584f, 0.586f, 0.614f, 0.77f}, /* Lo-Fi */
    {0.800f, 0.825f, 0.826f, 1.000f, 0.841f, 0.680f, 1.000f, 0.77f}, /* 201 */
    {0.821f, 0.841f, 0.840f, 1.000f, 0.822f, 0.692f, 1.000f, 0.77f}, /* Old */
    {0.872f, 0.889f, 0.885f, 0.729f, 0.729f, 0.744f, 0.771f, 0.77f}, /* Dark */
};
constexpr float kFbTipKnob = 0.85f;  /* knob position of the tipping point */
constexpr float kFbBelow   = 0.975f; /* loop gain reached just below it */
constexpr float kFbOver    = 1.25f;  /* top of the knob = 125 % of the tip */

float FeedbackIntensity(float knob, int style, int mode, float character)
{
    float tip = kTip[style][mode - 5] * (1.0625f - 0.2325f * character);
    if(knob <= kFbTipKnob)
    {
        float x = 1.f - knob / kFbTipKnob;
        return tip * kFbBelow * (1.f - powf(x, 1.6f));
    }
    float y = (knob - kFbTipKnob) / (1.f - kFbTipKnob);
    return fminf(tip * (kFbBelow + y * (kFbOver - kFbBelow)), 1.f);
}

// ---------------------------------------------------------------------------
// state
// ---------------------------------------------------------------------------
bool hold_latch = false, hold_momentary = false;
bool a_down = false, a_was_latched = false;
uint32_t a_press_ms = 0;

bool     b_down = false, b_shifted = false, b_long_done = false;
uint32_t b_press_ms = 0, last_tap_ms = 0;

bool reverse_on = false;
int  spring_type = SPRING_DUB;
int  mode        = 5;
int  style       = STYLE_201;

bool     gate_armed = false;
bool     gate_db    = false;
uint32_t gate_cnt   = 0;

/* clock (same scheme as TissdDelay: 4 PPQN, sample-timed, averaged) */
bool     is_clocked = false;
uint32_t sample_clock = 0, last_clock_tick = 0;
float    tick_samps = 6000.f, clock_quarter_ms = 500.f;
bool     time_held = false;
float    hold_knob = 0.f;
float    delay_ms  = 250.f;

float led_phase = 0.f;

/* LED pattern engine for the state LED */
int      blinks_left = 0;
uint32_t blink_t0    = 0;
uint32_t wink_until  = 0;

constexpr float kTimeSmoothSec  = 0.02f;
constexpr float kTimeBacklash   = 0.003f;
constexpr float kClockHyst      = 0.002f;
constexpr float kGateDebounceMs = 3.f;
constexpr float kKnobPickup     = 0.02f;
constexpr uint32_t kTapMs       = 400;
constexpr uint32_t kSpringHoldMs = 800;
constexpr uint32_t kDoubleTapMs  = 400; /* B release-to-release window */

float GetClockDivisor(float knob)
{
    static const float d[] = {1.f / 8,  1.f / 6, 1.f / 4, 3.f / 8, 1.f / 3, 1.f / 2,
                              3.f / 4,  2.f / 3, 1.f,     3.f / 2, 4.f / 3, 2.f,
                              3.f,      4.f,     6.f,     8.f};
    const int          n   = sizeof(d) / sizeof(d[0]);
    int                idx = (int)(fclamp(knob, 0.f, 1.f) * (n - 1) + 0.5f);
    return d[idx];
}

void StartBlinks(int n, uint32_t now)
{
    blinks_left = n;
    blink_t0    = now;
}

// ---------------------------------------------------------------------------
void AudioCallback(AudioHandle::InputBuffer in, AudioHandle::OutputBuffer out, size_t size)
{
#if TARAB_CPU_LOG
    cpu.OnBlockStart();
#endif
    panel.ProcessControls();
    const uint32_t now = System::GetNow();

    /* --- button B: tap = reverse, hold+turn = shift, long = spring ---- */
    if(panel.button_b.RisingEdge())
    {
        b_down      = true;
        b_shifted   = false;
        b_long_done = false;
        b_press_ms  = now;
    }
    float knob[NUM_PARAMS];
    for(int p = 0; p < NUM_PARAMS; p++)
        knob[p] = panel.Knob((Param)p);
    bool took = bank.Process(knob, b_down ? LAYER_SHIFT : LAYER_BASE);
    if(b_down && took)
        b_shifted = true;
    /* a long press with no knob turned ARMS the spring change (LED goes
     * solid); it happens on release, so pausing on B before reaching for a
     * shift knob can never change the spring by accident */
    if(b_down && !b_shifted && now - b_press_ms >= kSpringHoldMs)
        b_long_done = true;
    if(panel.button_b.FallingEdge() && b_down)
    {
        if(!b_shifted)
        {
            if(b_long_done)
            {
                spring_type = (spring_type + 1) % NUM_SPRINGS;
                StartBlinks(spring_type + 1, now);
            }
            else if(last_tap_ms != 0 && now - last_tap_ms < kDoubleTapMs)
            {
                /* double-tap: undo the first tap's reverse toggle, then
                 * clear. Single taps stay instant (no waiting to see if a
                 * second one comes). */
                reverse_on  = !reverse_on;
                machine.Clear();
                last_tap_ms = now - kDoubleTapMs; /* a third tap is a new tap */
            }
            else
            {
                reverse_on  = !reverse_on;
                last_tap_ms = now;
            }
        }
        b_down = false;
    }

    /* --- button A: tap = latch Hold, hold = momentary ---------------- */
    if(panel.button_a.RisingEdge())
    {
        a_down        = true;
        a_press_ms    = now;
        a_was_latched = hold_latch;
        if(!hold_latch)
            hold_momentary = true; /* engage instantly */
    }
    if(panel.button_a.FallingEdge() && a_down)
    {
        a_down             = false;
        bool tap           = (now - a_press_ms) < kTapMs;
        hold_momentary     = false;
        if(a_was_latched)
            hold_latch = false; /* any press releases a latched Hold */
        else if(tap)
            hold_latch = true;  /* short press latches */
    }

    /* --- freeze gate = Hold while high (armed once seen low) ---------- */
    bool gate_raw = panel.FreezeGate();
    if(!gate_raw)
        gate_armed = true;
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
    bool hold = hold_latch || hold_momentary || (gate_armed && gate_db);

    /* --- base layer values (knob + CV) -------------------------------- */
    auto base = [&](Param p) {
        return fclamp(bank.v[LAYER_BASE][p] + panel.Cv(p), 0.f, 1.f);
    };
    const float* sh = bank.v[LAYER_SHIFT];

    /* TIME: smoothed + backlash so a long delay sits dead still */
    static float time_s = 0.f, time_bl = 0.f, knob_s = 0.f;
    float        ctl_k  = (float)size / (kTimeSmoothSec * g_sr);
    fonepole(time_s, base(TIME), ctl_k);
    fonepole(knob_s, bank.v[LAYER_BASE][TIME], ctl_k);
    time_bl = fclamp(time_bl, time_s - kTimeBacklash, time_s + kTimeBacklash);
    float time_v = fclamp((time_bl - kTimeBacklash) / (1.f - 2.f * kTimeBacklash), 0.f, 1.f);

    sample_clock += size;
    if(panel.ClkInTrig())
    {
        float interval = (float)(sample_clock - last_clock_tick);
        if(interval > 0.010f * g_sr && interval < 1.5f * g_sr)
        {
            if(is_clocked && fabsf(interval - tick_samps) < 0.05f * tick_samps)
                tick_samps += 0.125f * (interval - tick_samps);
            else
                tick_samps = interval;
            float q = tick_samps * 4000.f / g_sr;
            if(!is_clocked || fabsf(q - clock_quarter_ms) > kClockHyst * clock_quarter_ms)
                clock_quarter_ms = q;
            is_clocked = true;
            time_held  = false;
        }
        last_clock_tick = sample_clock;
    }
    if(is_clocked && sample_clock - last_clock_tick > (uint32_t)(2.f * g_sr))
    {
        is_clocked = false;
        time_held  = true;
        hold_knob  = knob_s;
    }
    if(time_held && fabsf(knob_s - hold_knob) > kKnobPickup)
        time_held = false;
    if(is_clocked)
        delay_ms = clock_quarter_ms * GetClockDivisor(time_v);
    else if(!time_held)
        delay_ms = 10.f + powf(time_v, 2.5f) * (kMaxDelayMs - 10.f);
    delay_ms = fclamp(delay_ms, 10.f, kMaxDelayMs);

    /* MODE SELECTOR: Magnetic's modes 5..12 over the whole knob, 8
     * detents with hysteresis. Modes 1..4 are 5, 6, 7 and 9 without the
     * spring, which VERB at zero already gives, so they're left out and
     * each mode gets twice the travel. The top detent starts a little
     * early so a pot that doesn't quite reach 1.0 still gets there. */
    {
        float z  = fclamp(base(SIZE) * 1.04f, 0.f, 1.f) * 8.f;
        float lo = (float)(mode - 5) - 0.2f, hi = (float)(mode - 4) + 0.2f;
        if(z < lo || z > hi)
        {
            int m = (int)z + 5;
            m     = m < 5 ? 5 : (m > 12 ? 12 : m);
            if(m != mode)
            {
                mode       = m;
                wink_until = now + 40;
            }
        }
    }
    /* STYLE (shift SIZE): 4 detents with hysteresis */
    {
        float z  = sh[SIZE] * 4.f;
        float lo = (float)style - 0.15f, hi = (float)style + 1.15f;
        if(z < lo || z > hi)
        {
            int s = (int)z;
            s     = s < 0 ? 0 : (s > 3 ? 3 : s);
            if(s != style)
            {
                style = s;
                StartBlinks(style + 1, now);
            }
        }
    }

    /* --- machine parameters ------------------------------------------- */
    MachineParams mp;
    mp.mix       = base(MIX);
    mp.delay_ms  = delay_ms;
    mp.intensity = FeedbackIntensity(base(FBK), style, mode, sh[FBK]);
    {
        float v   = base(VERB);
        mp.reverb = v < 0.005f ? 0.f
                               : dbtoa(-30.f + 45.f * v) * fminf(v / 0.05f, 1.f);
    }
    mp.mode      = mode;
    mp.style     = style;
    mp.filter    = base(LPF);
    mp.input     = sh[MIX] * 2.f;
    mp.wow       = sh[TIME];
    mp.character = sh[FBK];
    mp.noise     = sh[VERB] * 100.f;
    mp.bass_db   = (sh[LPF] - 0.5f) * 30.f;
    mp.spring    = spring_type;
    mp.hold      = hold;
    mp.reverse   = reverse_on;
    machine.SetParams(mp, (int)size);

    for(size_t i = 0; i < size; i++)
        machine.Process(in[0][i], in[1][i], out[0][i], out[1][i]);

    /* --- LEDs + clock out ------------------------------------------------ */
    led_phase += (float)size / fmaxf(machine.DelaySamps(), 1.f);
    if(led_phase >= 1.f)
        led_phase -= 1.f;
    panel.SetLedTime(led_phase < (reverse_on ? 0.9f : 0.1f));
    panel.SetClkOut(led_phase < 0.1f);

    bool state = hold;
    if(b_down) /* shift flicker; solid = release now to change spring */
        state = (b_long_done && !b_shifted) ? true : ((now >> 5) & 1);
    if(blinks_left > 0)
    {
        uint32_t t = now - blink_t0;
        if(t >= 220)
        {
            blinks_left--;
            blink_t0 = now;
            t        = 0;
        }
        state = blinks_left > 0 && t < 110;
    }
    else if((int32_t)(wink_until - now) > 0)
        state = !state;
    if(machine.Clearing())
        state = true;
    panel.SetLedFreeze(state);
#if TARAB_CPU_LOG
    cpu.OnBlockEnd();
#endif
}

int main(void)
{
    panel.Init();
    panel.hw.SetAudioBlockSize(16);

    for(int i = 0; i < 2; i++) /* hello: both LEDs flash twice */
    {
        panel.SetLedTime(true);
        panel.SetLedFreeze(true);
        System::Delay(120);
        panel.SetLedTime(false);
        panel.SetLedFreeze(false);
        System::Delay(120);
    }

    g_sr = panel.hw.AudioSampleRate();
    tape = new(tape_raw) MagneticTape();
    machine.Init(g_sr, tape);
    bank.Init(kShiftDefaults);

#if TARAB_CPU_LOG
    panel.hw.StartLog(false);
    cpu.Init(panel.hw.AudioSampleRate(), panel.hw.AudioBlockSize());
#endif
    panel.StartAudio(AudioCallback);
    while(1)
    {
#if TARAB_CPU_LOG
        System::Delay(1000);
        panel.hw.PrintLine("cpu avg %d%%  max %d%%",
                           (int)(cpu.GetAvgCpuLoad() * 100.f),
                           (int)(cpu.GetMaxCpuLoad() * 100.f));
#endif
    }
}
