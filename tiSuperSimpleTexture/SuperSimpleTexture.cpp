/** SuperSimpleTexture.cpp — Tarab Instruments Super Simple Texture
 *
 *  Mutable Instruments Beads (granular texture synthesizer) on the tissd
 *  panel. The DSP under beads/ and stmlib/ is Emilie Gillet's original code,
 *  vendored almost untouched; this file replaces Beads' own hardware layer
 *  (beads.cc, ui.cc, cv_reader.cc, drivers/) with one written for six knobs,
 *  six CV jacks, two gates, two buttons and two LEDs.
 *
 *  Beads has 12 pots and 4 buttons. Here they are spread over three knob
 *  layers — plain, hold LEFT, hold RIGHT — with catch-on-move takeover (see
 *  texture_params.h) so changing layer never jumps a parameter.
 *
 *  panel knob    plain        hold LEFT (A)          hold RIGHT (B)
 *  ----------    ---------    -------------------    -----------------------
 *  MIX  (top)    DENSITY      FEEDBACK               INPUT GAIN (min = auto)
 *  TIME          TIME         time  attenurandomizer BUFFER  mono | stereo
 *  FBK           PITCH        pitch attenurandomizer -
 *  VERB          SHAPE        shape attenurandomizer LPF jack -> FEEDBACK
 *  SIZE          SIZE         size  attenurandomizer LPF jack -> DRY/WET
 *  LPF           DRY/WET      REVERB                 LPF jack -> REVERB
 *
 *  jacks: each CV jack follows the plain function of the knob it belongs to
 *         (FBK jack = pitch, 1V/oct). The LPF jack is Beads' assignable CV.
 *         clk_in = SEED, freeze_gate = FREEZE, clk_out = grain gate.
 *
 *  buttons:  tap LEFT          freeze on / off
 *            tap RIGHT         seed: leave latched mode (then RIGHT = grains
 *                              while held / tap tempo in delay mode)
 *            hold RIGHT 4 s    seed: back to latched
 *            RIGHT + tap LEFT  seed: back to latched (the quick way)
 *            LEFT + tap RIGHT  next audio quality
 *
 *  The README has the full reasoning, and what was left out.
 *
 *  Build: make            Flash: make program-dfu
 */

#include <algorithm>
#include <cmath>

#include "../tissd.h"
#include "util/CpuLoadMeter.h"

#include "stmlib/dsp/dsp.h"
#include "stmlib/utils/gate_flags.h"
#include "beads/dsp/processor.h"

#include "texture_params.h"
#include "texture_gain.h"

using namespace daisy;
using namespace tissd;

// ---------------------------------------------------------------------------
// What each knob does on each layer. Change the panel layout HERE.
// ---------------------------------------------------------------------------
// plain
static const Param kKnobDensity = MIX;
static const Param kKnobTime    = TIME;
static const Param kKnobPitch   = FBK;
static const Param kKnobShape   = VERB;
static const Param kKnobSize    = SIZE;
static const Param kKnobDryWet  = LPF;
// hold LEFT
static const Param kKnobFeedback = MIX;
static const Param kKnobReverb   = LPF;
/* the four attenurandomizers sit on the knob of the parameter they act on */
// hold RIGHT
static const Param kKnobGain       = MIX;
static const Param kKnobStereo     = TIME;
static const Param kKnobCvFeedback = VERB;
static const Param kKnobCvDryWet   = SIZE;
static const Param kKnobCvReverb   = LPF;

/** Which jack is Beads' assignable CV input. */
static const Param kJackAssign = LPF;

/** Power-on values of the two hidden layers (the plain layer just takes the
 *  pots as they stand). Order: MIX, TIME, FBK, VERB, SIZE, LPF. */
static const float kDefaultsA[texture::kNumKnobs] = {
    0.0f, /* feedback off */
    0.5f, /* time  attenurandomizer at noon = no randomization */
    0.5f, /* pitch        "                                   */
    0.5f, /* shape        "                                   */
    0.5f, /* size         "                                   */
    0.3f, /* a little reverb */
};
static const float kDefaultsB[texture::kNumKnobs] = {
    0.0f, /* input gain: automatic */
    0.0f, /* buffer: mono (L input only, 8 s at full quality) */
    0.5f, /* unused */
    0.0f, /* LPF jack -> feedback: none */
    1.0f, /* LPF jack -> dry/wet: full, so the jack follows its own knob */
    0.0f, /* LPF jack -> reverb: none */
};

// ---------------------------------------------------------------------------
// Tuning constants
// ---------------------------------------------------------------------------
/* Beads renders 4000 blocks a second at every sample rate. */
static const int kBlockRate = 4000;

/* A press shorter than this, with no knob turned, is a tap. Longer presses
 * without a knob are taken as "changed my mind" and do nothing. */
static const uint32_t kTapMs = 1000;
/* Holding RIGHT this long re-latches the seed (Beads' own figure). */
static const uint32_t kSeedLatchMs = 4000;

/* The panel can't sense a cable in clk_in, so the seed input counts as
 * patched from its first pulse until it has been quiet for this long. Beads'
 * clock divider gives up on a clock after 4 s; this is deliberately longer
 * so a slow clock doesn't flip the module back to free-running grains. */
static const uint32_t kSeedTimeoutMs = 8000;

/* Beads delays the seed input 2.5 ms so that CVs changing on the same clock
 * edge have settled before the grain reads them. In blocks. */
static const int kSeedDelayBlocks = 10;

/* Uncalibrated CV inputs sit a few mV off zero, which on a 60-semitone pitch
 * input is an audible detune with nothing patched. Readings inside this
 * window (about +-75 mV) are treated as exactly zero. */
static const float kCvDeadband = 0.015f;

/* Semitones across the pitch jack's -5V..+5V swing (1V/oct). Trim this if
 * tracking drifts over several octaves. */
static const float kVoctSpan = 60.0f;

/* Output is blanked for this long after the codec is restarted (a quality
 * change), as upstream does. In blocks. */
static const int kCodecTransitionBlocks = kBlockRate / 4;

/* Bring-up aid: if a block ever takes more than this share of its time slot,
 * both LEDs strobe for half a second. Nothing else on the panel could tell
 * you the processor is running out of time. */
static const float kCpuWarnLoad = 0.9f;

/* Largest block the callback will ever be handed (48 kHz / 4000 = 12). */
static const size_t kMaxBlockSize = 48;

// ---------------------------------------------------------------------------
// Memory. Beads keeps its 768 kB recording buffer in three 256 kB banks of
// internal RAM; the Patch SM doesn't have that much to spare, so the banks
// live in SDRAM. Plain byte arrays are safe there (no constructor to run
// before the SDRAM controller is up). The Processor object itself stays in
// internal RAM, where it is fastest.
// ---------------------------------------------------------------------------
static const size_t kBankSize = 256 * 1024;

static uint8_t DSY_SDRAM_BSS delay_bank_1[kBankSize];
static uint8_t DSY_SDRAM_BSS delay_bank_2[kBankSize];
static uint8_t DSY_SDRAM_BSS delay_bank_3[kBankSize];
static uint16_t              reverb_buffer[32768];

Tissd                panel;
beads::Processor     processor;
texture::GainControl gain_control;
texture::ParamBank   bank;
CpuLoadMeter         cpu_meter;

// ---------------------------------------------------------------------------
// State shared between the audio callback and the main loop
// ---------------------------------------------------------------------------
/* what the panel is asking for; main() applies it when it differs from what
 * the processor is running (that needs the codec stopped) */
static volatile int  req_media = beads::Processor::MEDIA_DIGITAL;
static volatile bool req_mono  = true;
static volatile bool frozen    = false; /* button or gate, last block */

static int codec_transition = 0;
static int knob_warmup      = kBlockRate / 10; /* 100 ms, in blocks */

// buttons
static bool     freeze_latch = false;
static bool     seed_locked  = true; /* Beads powers up latched */
static bool     seed_button  = false;
static uint32_t a_press_ms   = 0;
static uint32_t b_press_ms   = 0;
static bool     a_ignore     = false; /* this press was part of a combo */
static bool     b_ignore     = false;

// seed input
static bool             seed_history[kSeedDelayBlocks];
static int              seed_history_pos = 0;
static bool             seed_jack_prev   = false;
static bool             seed_patched     = false;
static uint32_t         seed_last_ms     = 0;
static stmlib::GateFlags previous_seed   = stmlib::GATE_FLAG_LOW;

// LEDs
static uint32_t quality_blink_start = 0;
static int      quality_blink_count = 0;
static uint32_t grain_blip_till     = 0;
static bool     prev_grain_gate     = false;
static uint32_t cpu_warn_till       = 0;

// ---------------------------------------------------------------------------
// Pot laws, as in beads/cv_reader.h
// ---------------------------------------------------------------------------
/** Attenurandomizer: -1..+1 with a dead zone at noon and a squared response,
 *  so small amounts are easy to dial in. */
static float AttenuverterLaw(float v)
{
    v -= 0.5f;
    v = (2.0f / 0.47f) * v * std::max(fabsf(v) - 0.03f, 0.0f);
    CONSTRAIN(v, -1.0f, 1.0f);
    return v;
}

/** Pitch knob: +-24 semitones with flat "virtual notches" on the musical
 *  intervals (unison, +-1, 3, 4, 7, 12, 24). */
static float DetuneLaw(float v)
{
    float detune = 2.0f * v - 1.0f;
    float sign   = detune < 0.0f ? -1.0f : 1.0f;
    detune       = detune * sign * 6.0f;
    CONSTRAIN(detune, 0.0f, 6.0f);
    MAKE_INTEGRAL_FRACTIONAL(detune);

    const float intervals[8] = {0.0f, 1.0f, 3.0f, 4.0f, 7.0f, 12.0f, 24.0f, 24.0f};

    detune_fractional = std::max((detune_fractional - 0.33333333f) * 1.5f, 0.0f);

    float a = intervals[detune_integral];
    float b = intervals[detune_integral + 1];
    return stmlib::Crossfade(a, b, stmlib::SmoothStep(detune_fractional)) * sign;
}

static float Deadband(float cv)
{
    return fabsf(cv) < kCvDeadband ? 0.0f : cv;
}

static float Clamp(float x, float lo, float hi)
{
    return x < lo ? lo : (x > hi ? hi : x);
}

// ---------------------------------------------------------------------------
void AudioCallback(AudioHandle::InputBuffer  in,
                   AudioHandle::OutputBuffer out,
                   size_t                    size)
{
    cpu_meter.OnBlockStart();
    panel.ProcessControls();
    uint32_t now = System::GetNow();

    const bool a = panel.button_a.Pressed();
    const bool b = panel.button_b.Pressed();

    // --- knobs through the takeover bank -----------------------------------
    /* A layer shows while exactly one button is held; both together is a
     * combo, not a layer. */
    int layer = texture::LAYER_BASE;
    if(a && !b)
        layer = texture::LAYER_A;
    else if(b && !a)
        layer = texture::LAYER_B;

    float knob[texture::kNumKnobs];
    for(int p = 0; p < texture::kNumKnobs; p++)
        knob[p] = panel.Knob((Param)p);
    /* libDaisy's smoothed knob readings start at zero and take a moment to
     * climb to where the pots really are. Let them land before the bank
     * looks at them, or it would mistake that climb for six knobs being
     * turned. The output is still muted at this point (codec_transition). */
    if(knob_warmup)
        --knob_warmup;
    else
        bank.Process(knob, layer);

    /* a button that was used to reach a hidden knob is not a tap */
    if(layer == texture::LAYER_A && bank.Moved())
        a_ignore = true;
    if(layer == texture::LAYER_B && bank.Moved())
        b_ignore = true;

    // --- LEFT button: freeze ------------------------------------------------
    if(panel.button_a.RisingEdge())
    {
        a_press_ms = now;
        a_ignore   = false;
        if(b)
        {
            /* RIGHT + LEFT: latch the seed (Beads' SEED + FREEZE combo) */
            seed_locked = true;
            seed_button = false;
            a_ignore = b_ignore = true;
        }
    }
    if(panel.button_a.FallingEdge())
    {
        /* Freeze toggles on RELEASE: on press it can't yet be told from the
         * start of a hold, and a wrong guess would un-freeze — and so start
         * overwriting — a buffer you meant to keep. For tight timing use the
         * freeze gate jack. */
        if(!a_ignore && (now - a_press_ms) < kTapMs)
            freeze_latch = !freeze_latch;
    }

    // --- RIGHT button: seed --------------------------------------------------
    if(panel.button_b.RisingEdge())
    {
        b_press_ms = now;
        b_ignore   = false;
        if(a)
        {
            /* LEFT + RIGHT: next quality, in Beads' order (brightest first).
             * Ignored while frozen, like upstream: changing quality wipes
             * the buffer. */
            if(!frozen)
            {
                req_media           = (req_media + 3) % 4;
                quality_blink_count = 4 - req_media;
                quality_blink_start = now;
            }
            a_ignore = b_ignore = true;
        }
    }
    /* out of latched mode the button IS the seed: grains while it is held */
    seed_button = b && !seed_locked && !b_ignore;
    if(b && !seed_locked && !b_ignore && (now - b_press_ms) >= kSeedLatchMs)
    {
        seed_locked = true;
        seed_button = false;
        b_ignore    = true;
    }
    if(panel.button_b.FallingEdge())
    {
        if(!b_ignore && seed_locked && (now - b_press_ms) < kTapMs)
            seed_locked = false;
    }

    // --- freeze --------------------------------------------------------------
    bool freeze_block = freeze_latch || panel.FreezeGate();
    frozen            = freeze_block;

    // --- seed input ----------------------------------------------------------
    bool seed_jack = panel.ClkIn();
    if(seed_jack && !seed_jack_prev)
    {
        seed_patched = true;
        seed_last_ms = now;
    }
    else if(seed_jack)
        seed_last_ms = now; /* a held gate keeps it alive */
    else if(seed_patched && (now - seed_last_ms) > kSeedTimeoutMs)
        seed_patched = false;
    seed_jack_prev = seed_jack;

    seed_history[seed_history_pos] = seed_jack;
    seed_history_pos               = (seed_history_pos + 1) % kSeedDelayBlocks;
    bool seed_delayed              = seed_history[seed_history_pos];

    if(size > kMaxBlockSize)
        size = kMaxBlockSize;

    bool              freeze[kMaxBlockSize];
    stmlib::GateFlags seed[kMaxBlockSize];
    for(size_t i = 0; i < size; i++)
    {
        freeze[i]     = freeze_block;
        previous_seed = seed[i]
            = stmlib::ExtractGateFlags(previous_seed, seed_delayed);
    }
    const stmlib::GateFlags* seed_input = seed_patched ? seed : NULL;
    if(!seed_patched)
        previous_seed = stmlib::GATE_FLAG_LOW;

    // --- hidden settings -----------------------------------------------------
    /* input gain: bottom of the knob is automatic, the rest is manual */
    float   gain_knob    = bank.Get(texture::LAYER_B, kKnobGain);
    uint8_t gain_setting = gain_knob < 0.03f
                               ? 0
                               : uint8_t(1.0f + (gain_knob - 0.03f) / 0.97f * 254.0f);

    /* mono | stereo, with a little hysteresis around the middle */
    float stereo_knob = bank.Get(texture::LAYER_B, kKnobStereo);
    if(!frozen)
    {
        if(stereo_knob > 0.55f)
            req_mono = false;
        else if(stereo_knob < 0.45f)
            req_mono = true;
    }

    // --- input ---------------------------------------------------------------
    beads::FloatFrame float_in[kMaxBlockSize];
    beads::FloatFrame float_out[kMaxBlockSize];
    gain_control.Process(!codec_transition,
                         gain_setting,
                         processor.mono(),
                         in[0],
                         in[1],
                         float_in,
                         size);

    if(codec_transition)
    {
        --codec_transition;
        for(size_t i = 0; i < size; i++)
            out[0][i] = out[1][i] = 0.0f;
        cpu_meter.OnBlockEnd();
        return;
    }

    // --- grain parameters ----------------------------------------------------
    /* Beads can sense whether a CV cable is patched and changes what the
     * attenurandomizer does accordingly. This panel can't, so:
     *   - a CV jack always adds to its knob at full depth
     *   - the attenurandomizer always sets the amount of INTERNAL randomness
     *     (noon = none, clockwise = uniform, counter-clockwise = peaky)
     * i.e. the "nothing patched" half of Beads' behaviour, plus plain CV. */
    beads::Parameters p;

    p.time.base = Clamp(bank.Get(texture::LAYER_BASE, kKnobTime)
                            + Deadband(panel.Cv(kKnobTime)),
                        0.0f,
                        1.0f);
    p.time.attenuverter = AttenuverterLaw(bank.Get(texture::LAYER_A, kKnobTime));
    p.time.cv           = 0.0f;
    p.time.has_cv       = false;

    /* SIZE fully clockwise is delay mode. That switch belongs to the knob
     * alone: CV can sweep grain size right up to the edge but never tips the
     * module into (or out of) delay mode by itself. */
    float size_knob = Clamp(bank.Get(texture::LAYER_BASE, kKnobSize) * 1.01f,
                            0.0f,
                            1.0f);
    p.size.base = size_knob > 0.975f
                      ? size_knob
                      : Clamp(size_knob + Deadband(panel.Cv(kKnobSize)),
                              0.0f,
                              0.975f);
    p.size.attenuverter = AttenuverterLaw(bank.Get(texture::LAYER_A, kKnobSize));
    p.size.cv           = 0.0f;
    p.size.has_cv       = false;

    p.shape.base = Clamp(bank.Get(texture::LAYER_BASE, kKnobShape)
                             + Deadband(panel.Cv(kKnobShape)),
                         0.0f,
                         1.0f);
    p.shape.attenuverter
        = AttenuverterLaw(bank.Get(texture::LAYER_A, kKnobShape));
    p.shape.cv     = 0.0f;
    p.shape.has_cv = false;

    p.pitch.base = DetuneLaw(bank.Get(texture::LAYER_BASE, kKnobPitch))
                   + Deadband(panel.Cv(kKnobPitch)) * kVoctSpan;
    p.pitch.attenuverter
        = AttenuverterLaw(bank.Get(texture::LAYER_A, kKnobPitch));
    p.pitch.cv     = 0.0f;
    p.pitch.has_cv = false;

    p.monophonic_mode = false;

    beads::ModulatedParameter d;
    d.base = bank.Get(texture::LAYER_BASE, kKnobDensity);
    d.cv   = Deadband(panel.Cv(kKnobDensity));

    // --- mix parameters ------------------------------------------------------
    /* the assignable CV reaches all three, each by its own amount */
    float assign_cv = Deadband(panel.Cv(kJackAssign));

    beads::Processor::MixParameters m;
    m.feedback = Clamp(bank.Get(texture::LAYER_A, kKnobFeedback) * 1.005f
                           + assign_cv * bank.Get(texture::LAYER_B, kKnobCvFeedback),
                       0.0f,
                       1.0f);
    m.dry_wet = Clamp(bank.Get(texture::LAYER_BASE, kKnobDryWet) * 1.005f
                          + assign_cv * bank.Get(texture::LAYER_B, kKnobCvDryWet),
                      0.0f,
                      1.0f);
    m.reverb_amount
        = Clamp(bank.Get(texture::LAYER_A, kKnobReverb) * 1.005f
                    + assign_cv * bank.Get(texture::LAYER_B, kKnobCvReverb),
                0.0f,
                1.0f);
    m.output_gate = false; /* we have a real gate jack for this */

    beads::SeedButtonState seed_button_state
        = seed_locked ? beads::SEED_BUTTON_STATE_LOCKED
                      : (seed_button ? beads::SEED_BUTTON_STATE_ON
                                     : beads::SEED_BUTTON_STATE_OFF);

    // --- audio ---------------------------------------------------------------
    processor.Process(
        seed_button_state, seed_input, freeze, d, p, m, float_in, float_out, size);

    for(size_t i = 0; i < size; i++)
    {
        out[0][i] = Clamp(float_out[i].l, -1.0f, 1.0f);
        out[1][i] = Clamp(float_out[i].r, -1.0f, 1.0f);
    }

    // --- gate out ------------------------------------------------------------
    bool grain_gate = processor.gate();
    panel.SetClkOut(grain_gate);
    if(grain_gate && !prev_grain_gate)
        grain_blip_till = now + 30;
    prev_grain_gate = grain_gate;

    // --- LEDs ----------------------------------------------------------------
    // left LED (CLOCK): the seed. Latched = lit, winking off on each grain;
    // otherwise dark, lighting on each grain. Blinks while a layer is held.
    bool time_led;
    if(layer == texture::LAYER_B && seed_locked)
        time_led = (now >> 5) & 1; /* layer B — twice as fast */
    else if(layer == texture::LAYER_A)
        time_led = (now >> 6) & 1; /* layer A */
    else
    {
        bool blip = now < grain_blip_till;
        time_led  = seed_locked ? !blip : (blip || seed_button);
    }
    panel.SetLedTime(time_led);

    // right LED (STATE): freeze. A quality change briefly takes it over to
    // count out the new setting, and it flickers while auto-gain is listening.
    bool          state_led;
    const uint32_t kBlinkOn = 120, kBlinkPeriod = 300;
    uint32_t       since = now - quality_blink_start;
    if(quality_blink_count
       && since < uint32_t(quality_blink_count) * kBlinkPeriod + 400)
    {
        state_led = since < uint32_t(quality_blink_count) * kBlinkPeriod
                    && (since % kBlinkPeriod) < kBlinkOn;
    }
    else
    {
        quality_blink_count = 0;
        state_led           = freeze_block;
        if(!freeze_block && gain_control.adjusting())
            state_led = (now & 127) < 20;
    }
    panel.SetLedFreeze(state_led);

    cpu_meter.OnBlockEnd();
    if(cpu_meter.GetMaxCpuLoad() > kCpuWarnLoad)
    {
        cpu_warn_till = now + 500;
        cpu_meter.Reset();
    }
    if(now < cpu_warn_till)
    {
        bool strobe = (now >> 4) & 1;
        panel.SetLedTime(strobe);
        panel.SetLedFreeze(strobe);
    }
}

// ---------------------------------------------------------------------------
/** (Re)starts the codec at the rate the current quality setting wants.
 *  Three of the four qualities run the converter at 48 kHz; "cold digital"
 *  really does clock it at 32 kHz, as Beads does. */
static void ConfigureAndStartCodec(bool reset_gain_control)
{
    int sr = int(processor.sample_rate());
    panel.hw.SetAudioSampleRate(float(sr));
    panel.hw.SetAudioBlockSize(sr / kBlockRate);

    gain_control.Init(
        float(sr),
        processor.media() == beads::Processor::MEDIA_DIRTY_TAPE
            ? texture::GainControl::SOFT_CLIPPING_MODE_ON
            : (processor.media() == beads::Processor::MEDIA_CLEAN_TAPE
                   ? texture::GainControl::SOFT_CLIPPING_MODE_DYNAMIC
                   : texture::GainControl::SOFT_CLIPPING_MODE_OFF),
        reset_gain_control);

    for(int i = 0; i < kSeedDelayBlocks; i++)
        seed_history[i] = false;

    cpu_meter.Init(float(sr), sr / kBlockRate);

    codec_transition = kCodecTransitionBlocks;

    /* panel.StartAudio() re-initialises the two buttons, which wipes their
     * debounce history: a button still held down would then report a brand
     * new press. A quality change is LEFT held + RIGHT tapped, so restarting
     * that way made the gesture re-fire for as long as both were down. The
     * callback rate is 4 kHz at every sample rate, so once is enough. */
    static bool buttons_started = false;
    if(!buttons_started)
    {
        panel.StartAudio(AudioCallback);
        buttons_started = true;
    }
    else
        panel.hw.StartAudio(AudioCallback);
}

int main(void)
{
    panel.Init();

    /* Both buttons held at power-up: drop into the Daisy bootloader and wait
     * there for a new firmware (`make program-dfu`). With the fast-booting
     * bootloader its own window for catching an update is only 10 ms, so
     * this is the practical way back in. Does nothing useful in a
     * BOOT_NONE build, where there is no Daisy bootloader to land in. */
#ifdef BOOT_APP
    System::Delay(20);
    if(panel.button_a.RawState() && panel.button_b.RawState())
        System::ResetToBootloader(System::BootloaderMode::DAISY_INFINITE_TIMEOUT);
#endif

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

    /* SDRAM comes up holding garbage, not zeroes */
    std::fill(&delay_bank_1[0], &delay_bank_1[kBankSize], 0);
    std::fill(&delay_bank_2[0], &delay_bank_2[kBankSize], 0);
    std::fill(&delay_bank_3[0], &delay_bank_3[kBankSize], 0);

    uint8_t* delay_buffers[3] = {delay_bank_1, delay_bank_2, delay_bank_3};
    processor.Init(delay_buffers, reverb_buffer);
    processor.Configure(beads::Processor::Media(int(req_media)), req_mono);

    bank.Init();
    bank.SetDefaults(texture::LAYER_A, kDefaultsA);
    bank.SetDefaults(texture::LAYER_B, kDefaultsB);

    ConfigureAndStartCodec(true);

    while(1)
    {
        /* Quality and mono/stereo both re-plan the recording buffer, and one
         * quality changes the converter's sample rate, so they are applied
         * here with the codec stopped rather than from inside the callback.
         * Never while frozen — it would wipe what is being held. */
        beads::Processor::Media media = beads::Processor::Media(int(req_media));
        bool                    mono  = req_mono;
        bool media_changed            = media != processor.media();
        bool mono_changed             = mono != processor.mono();

        if((media_changed || mono_changed) && !frozen)
        {
            panel.hw.StopAudio();
            processor.Configure(media, mono);
            ConfigureAndStartCodec(mono_changed);
        }
        System::Delay(5);
    }
}
