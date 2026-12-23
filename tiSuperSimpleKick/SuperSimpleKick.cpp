/** SuperSimpleKick.cpp — Tarab Instruments Super Simple Kick
 *
 *  A Battering-Ram-class kick drum for the tissd panel (Daisy Patch SM).
 *  One voice (kick_voice.cpp), the five Ram knobs on the base layer, the
 *  Ram's buttons and menu behind the two hold layers. See DESIGN.md for
 *  the study and README.md for the panel.
 *
 *  BUTTONS
 *    LEFT  tap  = manual trigger          hold = layer 1 (shape)
 *    RIGHT tap  = drive type FOLD / CLIP  hold = layer 2 (setup)
 *  LEDS
 *    right (STATE) = drive type: off = fold, on = clip
 *    left  (CLOCK) = trigger flash; blinks while a layer is held
 *  JACKS
 *    every CV jack sums into its knob, except jack 2 = V/OCT (0 V = C2)
 *    gIn1 = trigger (gate, in gate mode)   gIn2 = accent
 *    gOut = duck gate: high while the kick is audibly ringing
 *
 *  Runs the codec at 96 kHz: one voice is cheap, and the clipped click
 *  sweep aliases at 48 kHz. Both LEDs strobing together = a block ran over
 *  90% CPU (see kCpuWarnLoad).
 *
 *  Build: make            Flash: make program-dfu
 */

#include "daisysp.h"
#include "../tissd.h"
#include "util/CpuLoadMeter.h"
#include "ti_voice.h"
#include "ti_params.h"

using namespace daisy;
using namespace tissd;

// V/OCT calibration — identical to Super Simple Osc so a cable means the same
// thing on both firmwares. Bipolar input: -5..+5 V reads -1..+1.
static const float kVoctSpan = 60.f; /* semitones across -5V..+5V */
static const float kVoctBase = 36.f; /* MIDI note at 0V (C2) */

/* The voice has no big buffers, so it lives in ordinary RAM. Still placement-
 * new'd in main() after panel.Init() — same discipline as the osc. */
static const size_t                   kKickArena = ti::kKickVoiceBytes;
alignas(8) static unsigned char       kick_mem[kKickArena];

Tissd         panel;
ti::Voice*    voice = nullptr;
ti::ParamBank bank;

static float g_sr = 96000.f;

/* If any audio block ever uses more than this share of its time, both LEDs
 * strobe together until power-off: the voice is too heavy at 96 kHz. */
static const float kCpuWarnLoad = 0.9f;
CpuLoadMeter       cpu_meter;

static bool     prev_gate       = false;
static uint32_t gate_flash_till = 0;

static const uint32_t kTapMs        = 250; /* shorter than this = a tap */
static const uint32_t kManualNoteMs = 150;
static uint32_t       a_press_ms    = 0;
static uint32_t       manual_till   = 0;
static uint32_t       b_press_ms    = 0;
static bool           b_held        = false;

// ---------------------------------------------------------------------------
void AudioCallback(AudioHandle::InputBuffer,
                   AudioHandle::OutputBuffer out,
                   size_t                    size)
{
    cpu_meter.OnBlockStart();
    panel.ProcessControls();
    uint32_t now = System::GetNow();

    // --- buttons -----------------------------------------------------------
    if(panel.button_b.RisingEdge())
    {
        b_press_ms = now;
        b_held     = false;
    }
    if(panel.button_b.Pressed() && (now - b_press_ms) >= kTapMs)
        b_held = true;
    if(panel.button_b.FallingEdge())
    {
        if(!b_held)
        {
            /* tap: flip the drive type. DRIVE BLEND lives on layer 1, so
             * writing the slot here can't be overridden by the pot until
             * that layer is shown and the pot is moved. */
            float cur = bank.Get(0, ti::LAYER_SHIFT, ti::K_SIZE);
            bank.Set(0, ti::LAYER_SHIFT, ti::K_SIZE, cur >= 0.5f ? 0.f : 1.f);
        }
        b_held = false;
    }

    if(panel.button_a.RisingEdge())
        a_press_ms = now;
    if(panel.button_a.FallingEdge() && (now - a_press_ms) < kTapMs)
        manual_till = now + kManualNoteMs;

    bool shift = panel.button_a.Pressed();
    int  layer = b_held ? ti::LAYER_SHIFT2
                        : (shift ? ti::LAYER_SHIFT : ti::LAYER_BASE);

    // --- knobs through the takeover bank -----------------------------------
    float knob[ti::kNumKnobs];
    for(int p = 0; p < ti::kNumKnobs; p++)
        knob[p] = panel.Knob((Param)p);
    bank.Process(knob, 0, layer);

    // --- gates -------------------------------------------------------------
    bool gate_jack = panel.ClkIn();
    bool gate      = gate_jack || (now < manual_till);
    bool gate_on   = gate && !prev_gate;
    bool gate_off  = !gate && prev_gate;
    prev_gate      = gate;
    if(gate_on)
        gate_flash_till = now + 40;

    // --- control struct ----------------------------------------------------
    ti::Ctl c;
    c.sr     = g_sr;
    int voct = voice->VoctChannel();
    for(int p = 0; p < ti::kNumKnobs; p++)
    {
        float v = bank.Get(0, ti::LAYER_BASE, p);
        if(p != voct)
            v += panel.Cv((Param)p); /* jack 6 on LEVEL = velocity */
        c.p[p]    = ti::Clamp01f(v);
        c.alt[p]  = bank.Get(0, ti::LAYER_SHIFT, p);
        c.alt2[p] = bank.Get(0, ti::LAYER_SHIFT2, p);
    }
    c.note      = kVoctBase + panel.Cv((Param)voct) * kVoctSpan;
    c.gate      = gate;
    c.gate_jack = gate_jack;
    c.gate_on   = gate_on;
    c.gate_off  = gate_off;
    c.accent    = panel.FreezeGate();
    c.shift     = shift;

    voice->SetControls(c);

    // --- audio -------------------------------------------------------------
    for(size_t i = 0; i < size; i++)
    {
        float l, r;
        voice->Process(l, r);
        out[0][i] = l;
        out[1][i] = r;
    }

    // --- LEDs and gate out -------------------------------------------------
    panel.SetLedFreeze(bank.Get(0, ti::LAYER_SHIFT, ti::K_SIZE) >= 0.5f);

    bool time_led;
    if(b_held)
        time_led = (now >> 5) & 1; /* layer 2 — twice as fast */
    else if(shift)
        time_led = (now >> 6) & 1; /* layer 1 */
    else
        time_led = now < gate_flash_till;
    panel.SetLedTime(time_led);

    panel.SetClkOut(voice->DuckGate());

    if(cpu_meter.GetMaxCpuLoad() > kCpuWarnLoad)
    {
        bool strobe = (now >> 4) & 1; /* both LEDs, together, fast */
        panel.SetLedTime(strobe);
        panel.SetLedFreeze(strobe);
    }
    cpu_meter.OnBlockEnd();
}

// ---------------------------------------------------------------------------
static void ArenaError()
{
    while(1)
    {
        panel.SetLedTime(true);
        panel.SetLedFreeze(false);
        System::Delay(80);
        panel.SetLedTime(false);
        panel.SetLedFreeze(true);
        System::Delay(80);
    }
}

int main(void)
{
    panel.Init();

    for(int i = 0; i < 2; i++)
    {
        panel.SetLedTime(true);
        panel.SetLedFreeze(true);
        System::Delay(120);
        panel.SetLedTime(false);
        panel.SetLedFreeze(false);
        System::Delay(120);
    }

    panel.hw.SetAudioSampleRate(SaiHandle::Config::SampleRate::SAI_96KHZ);
    panel.hw.SetAudioBlockSize(32); /* 3 kHz control rate */
    g_sr = panel.hw.AudioSampleRate();

    voice = ti::CreateKickVoice(kick_mem, kKickArena);
    if(voice == nullptr)
        ArenaError();
    voice->Init(g_sr);

    bank.Init();
    for(int l = 0; l < ti::NUM_LAYERS; l++)
    {
        float d[ti::kNumKnobs];
        voice->Defaults(l, d);
        bank.SetDefaults(0, l, d);
    }

    cpu_meter.Init(panel.hw.AudioSampleRate(), panel.hw.AudioBlockSize());
    panel.StartAudio(AudioCallback);
    while(1)
    {
        // everything happens in the audio callback
    }
}
