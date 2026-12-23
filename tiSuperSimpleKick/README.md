# Super Simple Kick

A kick drum firmware for the supersimple daisy, modelled on the Shakmat
Battering Ram: one sine, a two-knob pitch envelope, a fold/clip drive stage.
The study behind it is in [DESIGN.md](DESIGN.md).

Everything you need for a techno kick is on the plain knobs. The two hold
layers carry the Ram's buttons and menu plus a few extras.

```
make              # build  (~90 kB, internal flash, no bootloader)
make program-dfu  # flash: hold BOOT, tap RESET, release BOOT, then run this
```

The `dfu-util: Error during download get_status` / `Error 74` at the end of
`program-dfu` is the leave/reset request, not the write. "File downloaded
successfully" above it is the result.

## Panel

Controls are named by the general print: knobs 1–6, each CV jack printed
with the number of the knob it feeds, gates gIn1 / gIn2 / gOut.

### Plain knobs

| knob | | range | jack |
|---|---|---|---|
| 1 | **DECAY** | time to silence, 60 ms – 5 s | 1 sums into the knob |
| 2 | **PITCH** | C1 – C3, C2 at centre | **2 = V/OCT**, 1 V/oct, 0 V = C2 |
| 3 | **DEPTH** | pitch-envelope time, 1.5 – 250 ms | 3 sums into the knob |
| 4 | **CLICK** | pitch-envelope amount, 0 – 5 octaves | 4 sums into the knob |
| 5 | **DRIVE** | fold or clip amount | 5 sums into the knob |
| 6 | **LEVEL** | output level | **6 = VELOCITY**, 0 – 5 V |

DRIVE in FOLD (the default) is a wavefolder run in parallel with the clean
sine. It only ever adds harmonics, with an octave-heavy, asymmetric flavour,
and the fundamental stays at full level at every setting. Up to about 10
o'clock it adds bite that carries the kick through a busy mix. From noon it
is properly wavefoldy. The folding follows the hit, so the harmonics last
into the body instead of only the first few milliseconds. CLIP is the
squashed, compressed alternative for long rumbles.

CLICK and DEPTH are one envelope. DEPTH at minimum makes the sweep so fast
it is a click; DEPTH up makes it a 909-style pitch bend. There is no noise
in the basic sound.

LEVEL is the level with nothing in jack 6. With a CV patched, the knob is
the level at 0 V and the CV adds to it. Velocity is sampled at the moment
of the trigger, so moving it mid-note does nothing until the next hit.

### Gates and buttons

| | |
|---|---|
| gIn1 | trigger. In gate mode, the kick holds while the gate is high |
| gIn2 | accent: a high level at the trigger pushes velocity to maximum and adds drive |
| gOut | duck gate: high while the kick is audibly ringing. Patch to a VCA or slew for sidechain ducking |
| LEFT tap | manual trigger |
| RIGHT tap | drive type: FOLD or CLIP. Right LED off = fold, on = clip |
| LEFT hold | layer 1 (shape), left LED blinks |
| RIGHT hold | layer 2 (setup), left LED blinks faster |

Knobs catch on move: entering a layer never jumps a value, a knob only takes
over once you move it.

### Layer 1, hold LEFT: shape

| knob | | |
|---|---|---|
| 1 | **PUNCH** | attack, 0.2 – 15 ms |
| 2 | **FINE** | ±1 semitone |
| 3 | **SWEEP CURVE** | pitch-envelope shape: exponential (Ram) to softer, 808-ish |
| 4 | **TRANSIENT** | short filtered noise burst on top of the click |
| 5 | **DRIVE BLEND** | continuous fold → clip. The RIGHT tap sets this to either end |
| 6 | **TONE** | post-drive lowpass, 20 kHz down to 300 Hz |

### Layer 2, hold RIGHT: setup

| knob | | |
|---|---|---|
| 1 | **GATE MODE** | below half: trigger. Above half: gate with hold |
| 2 | **PITCH RANGE** | below half: 2 octaves (C1 – C3). Above: 5 octaves (C0 – C5) |
| 3 | **HPF** | bottom = off. Otherwise a 3rd-order low-cut, 20 – 120 Hz |
| 4 | **ACCENT** | how much drive gIn2 adds |
| 5 | **VEL → DRIVE** | how much of velocity feeds the drive stage instead of the output level |
| 6 | **OUT TRIM** | −12 – 0 dB |

## A starting point

With the pots set like this you get a straight techno kick:

| | |
|---|---|
| DECAY | 10 o'clock |
| PITCH | 10 o'clock (around 48 Hz) |
| DEPTH | 10 o'clock |
| CLICK | 11 o'clock |
| DRIVE | 10 o'clock, fold |
| LEVEL | 3 o'clock |

For a long rumble: DECAY to 2 o'clock, DEPTH to 12, drive to CLIP at 1
o'clock, HPF on (layer 2, knob 3 to 10 o'clock), TONE down to 11 o'clock.

## Differences from the Battering Ram

Added: a CV jack on DEPTH, continuous fold/clip blend, TONE, TRANSIENT, an
accent gate, sweep curve, adjustable HPF cutoff, velocity into drive.

Missing: the envelope CV output (the panel has no CV out; gOut is the
substitute), store/recall and presets, pitch lock.

## Notes

- Runs the codec at 96 kHz with a 32-sample block. One voice is cheap, and
  the clipped click sweep aliases at 48 kHz.
- `ti_voice.h` and `ti_params.h` are copies of the Super Simple Osc headers
  with two additions (`Voice::DuckGate()`, `ParamBank::Set()`), so the engine
  can be dropped into the osc as a mode later.
- Both LEDs strobing together means an audio block ran over 90 % CPU.
- `tools/host_render.cpp` renders the engine on a desktop and prints levels,
  harmonics and retrigger jumps. Build and usage are in its header.
- `web/` is a browser demo: `kick_engine.js` is a line-for-line port of
  `kick_voice.cpp`, and `index.html` is the panel. When the engine changes,
  change the port to match, then run `tools/compare_js.js`, which renders the
  same hits through both and fails above −50 dB of difference. Build and usage
  are in its header.
- 2026-11-27: two changes after the first listening on hardware, where the
  kick got buried in the mix.
  - `daisysp::DcBlock` has a fixed 0.99 pole whatever the sample rate. At
    96 kHz that is a ~150 Hz high-pass, and it was cutting the 49 Hz
    fundamental by about 10 dB. It is replaced by a 5 Hz DC blocker.
  - FOLD was a static shaper after the envelope, so the body of the hit was
    a bare sine with no harmonics. It is now the parallel folder described
    above. The output safety is a smooth tanh shoulder instead of a clamp.
  - The first v2 flash wouldn't boot (LEDs alternating): the fold's Bessel
    tables pushed the voice past its 2 kB arena. The arena size now lives in
    `ti_voice.h` (`kKickVoiceBytes`), shared with the harness, and a
    `static_assert` breaks the build if the voice outgrows it.
