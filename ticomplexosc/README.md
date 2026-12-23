# Super Simple Osc

Three-in-one oscillator/voice firmware for the **tissd** PCB (Daisy Patch SM) —
the sound-making counterpart to the Super Simple Delay on the same board.
Same panel as `TissdDelay`, completely different job: this one makes the sound
instead of processing it.

| mode | STATE led (right) | engine | status |
|------|-------------------|--------|--------|
| 1 | **off** | **DRONE** — additive stack + wavefolder + bitcrush | implemented |
| 2 | **on** | **ACID** — Open303 TB-303 model | implemented |
| 3 | **blinking** | **PERC** — FM percussion, heavy kicks → hats off one voice | implemented |

**RIGHT button (B) cycles the mode.** All three engines are real now.

---

## Panel

**Both buttons open a shift layer when HELD**, giving three layers of six:

| | left LED |
|---|---|
| plain knobs | follows the gate |
| **hold LEFT (A)** | blinks |
| **hold RIGHT (B)** | blinks twice as fast |

**Tapping the RIGHT button still cycles the mode** — only a hold shifts. (The
mode now changes on release, since a press can't yet be told apart from the
start of a hold.) **Tapping the LEFT button** plays a manual note, useful for
bring-up and for hearing the thing with nothing patched.

Knobs use **catch-on-move takeover** across all 3 modes × 3 layers × 6 knobs:
switching mode or layer never jumps a parameter. A knob is ignored until you move it ~2% of its travel, then it takes
over. (A knob already sitting on the stored value takes over immediately.)

### Shared jacks — all modes

| jack | function |
|------|----------|
| `clk_in` (top L) | **GATE / TRIGGER** — note on/off |
| `freeze_gate` (top M) | **ACCENT** — high at gate-on = accented note |
| `time cv` (mid, jack 1) | **V/OCT** — 1V/oct, 0V = C2. The TIME knob has no CV in exchange |
| every other CV jack | sums into its own knob, base layer only |
| `clk_out` | gate thru |
| `inL` / `inR` | unused (free for a future external-input mode) |

### Mode 1 — DRONE (STATE led off)

Additive, not subtractive: there is no tone filter in the path. It starts at a
pure sine and *adds* harmonics — a 16-partial stack shaped by four controls,
then a smooth wavefolder with a symmetry offset, then MANGLE. Three copies of
the stack drift against each other for the beating.

| knob | base | hold LEFT | hold RIGHT |
|------|------|-----------|------------|
| MIX (top) | **OCTAVE** −3…+2 | **FINE TUNE** ±1 st | **GLIDE** 0…4 s |
| TIME (mid L) | **PARTIALS** 1…16 | **EVEN/ODD** | **ATTACK** 1 ms…4 s |
| FBK (mid R) | **MANGLE** | **MANGLE CHAR** hold ↔ crush | **DECAY** 1 ms…8 s |
| VERB (bot L) | **FOLD** | **SYMMETRY** | **DAMP** |
| SIZE (bot M) | **DRIFT** | **DRIFT RATE** 0.02…0.5 Hz | **BASE PARTIAL** 1…8 |
| LPF (bot R) | **TILT** dark ↔ bright | **WIDTH** mono ↔ wide | **LEVEL** |

**With no cable in the gate jack it stays a drone.** Patch one and it becomes an
attack / hold-while-held / decay envelope. The jack must read low once and then
high before the envelope takes over, so neither a floating input nor the manual
button tap can latch it — that latch is what silenced this mode before.

**MANGLE replaces the old noise layer.** Bitcrush quantises the wave, sample-hold
freezes it a few samples at a time, and MANGLE CHARACTER slides between them —
one end pure aliasing, the other pure quantisation. It sits *after* the folder,
so the fold stays smooth and the mangle is the last thing to happen, with DAMP
on hand to take the top off.

**The folder is a sine fold, not a triangle fold.** daisysp's `Wavefolder` turns
around on hard corners, which sprayed high harmonics and read as clipping rather
than folding — unpredictably so, since the drift moves the level across fold
boundaries. `SineFold` turns around smoothly, so the same amount of folding is
far gentler up top. FOLD at zero crossfades to dry, so it is exactly clean.

Basic shapes, since the stack can make all of them: **sine** = PARTIALS at
minimum. **Saw** = TILT to slope 1 (around 11 o'clock), PARTIALS up, EVEN/ODD
full. **Square** = same but EVEN/ODD to odd only. **Triangle** = odd only with
TILT darker. FOLD and MANGLE then take any of them somewhere else.

### Mode 2 — ACID (STATE led on)

| knob | base layer | hold A (shift) |
|------|-----------|----------------|
| MIX (top) | **OCTAVE** −2…+2, detented | **DRIVE** — post-filter overdrive |
| TIME (mid L) | **DECAY** — filter env, 30…3000 ms | **SLIDE TIME** 0…250 ms (303 = 60) |
| FBK (mid R) | **ENV MOD** 0…100 % | **AMP DECAY** 16…3000 ms (303 = 1230) |
| VERB (bot L) | **ACCENT** amount 0…100 % | **WAVEFORM** saw ↔ square |
| SIZE (bot M) | **RESONANCE** 0…100 % | **VOLUME** −24…+12 dB |
| LPF (bot R) | **CUTOFF (VCF)** 200 Hz…6 kHz | **FINE TUNE** ±1 semitone |

**Slides.** One gate jack can't express overlapping notes, so pitch is read from
V/OCT every block and pushed through the 303's own slew limiter. Turn SLIDE up
and every pitch change glides; at 0 it snaps. Accent decay is fixed at the stock
303's 200 ms.

**Distortion** is a separate stage after the filter, not `TeeBeeFilter::setDrive`
— in `TB_303` filter mode Open303 ignores its own drive parameter.

### Mode 3 — PERC (STATE led blinking)

Tuned for heavy FM kicks first, with hats still reachable at the other end of
the same knobs. **The defaults are a usable heavy kick as they stand** — 44 Hz
fundamental, 0.8-octave sweep, 300 ms body, a little saturation.

| knob | base | hold LEFT | hold RIGHT |
|------|------|-----------|------------|
| MIX (top) | **DECAY** 10 ms…2 s | **PITCH DECAY** 3…300 ms | **TUNE** −24…+12 st |
| TIME (mid L) | **FM RATIO** detented | **PITCH AMOUNT** 0…2 oct | **FM DECAY** 3 ms…1 s |
| FBK (mid R) | **FM INDEX** | **DRIVE** | **SUB** |
| VERB (bot L) | **NOISE** | **NOISE COLOUR** | **AMP CURVE** snappy…soft |
| SIZE (bot M) | **LEVEL** — velocity | **PHASER** depth | **CLICK** |
| LPF (bot R) | **TONE** | **PHASER RATE** 0.05…8 Hz | **TONE Q** |

Needs a trigger on `clk_in`. **Velocity is sampled at the hit**, so CV on the
`rsize` jack can't warble a tail that's already ringing.

**It is phase modulation, not frequency modulation.** The first version computed
`carrierFreq = f + mod * index * f * 0.5` and clamped at zero. The deviation
reached six times the carrier frequency, so the carrier spent most of each cycle
pinned at DC — a hard discontinuity that buzzes instead of folding into
sidebands, which is why there was no fundamental to hear. And because the
deviation scaled with the *carrier* rather than the modulator, the real FM index
worked out as `index/(2·ratio)`, so RATIO changed the brightness as a side
effect. Phase modulation has neither problem: the offset is bounded by
construction and the index is the peak phase deviation in radians, independent
of ratio. **Index 0.5–2 is kick territory, 4+ goes metallic**, and the knob is
squared so the bottom half of its travel covers the useful kick range.

**FM DECAY is the control that makes a kick a kick.** The modulator has its own
envelope, so the FM is loud for the first few tens of milliseconds and then
gone, leaving a clean sine body to ring out. Without it the modulator runs
flat-out for the whole note and you get a buzz with no body — which is what the
first version did. **SUB** adds an unswept sine at the base frequency
underneath: the swept FM supplies the punch, the sub supplies the floor.

**TONE is a pure lowpass for the first half of its travel.** It used to start
crossfading toward bandpass immediately, so its own default of 0.3 was already
60 % bandpass at ~500 Hz, which removes a kick's fundamental. Only the top half
morphs, and it routes through bandpass rather than straight to highpass because
a plain low/high crossfade cancels into a notch.

Other things worth knowing: **RATIO is detented** to 11 useful values, because a
kick almost always wants exactly 1 or 2 and those are impossible to land on with
a continuous pot. **DECAY now means the body length directly** (the noise rings
on 1.4× longer for snares, rather than the body being scaled to 0.7×). Drive
sits *ahead* of the filter so TONE can tame the harmonics it adds. Body and
noise cross-fade at constant power, so both stay present in the middle of the
NOISE knob where snares live.

Starting points: **kick** — the defaults. Heavier: tune down, sub up, decay
longer. **Snare** — noise ~50 %, colour pink, decay ~200 ms, tone mid.
**Rim** — ratio high, index up, decay short, noise off. **Hat** — noise full,
colour white, decay ~40 ms, tone near max, phaser up.

---

## The engine

`open303/` is Robin Schmidt's **Open303** (MIT — see `open303/LICENSE`), taken
from [midilab/jc303](https://github.com/midilab/jc303)'s copy of the
[upstream sources](https://github.com/RobinSchmidt/Open303). That's the real
model: mip-mapped 303 saw/square wavetables, the TeeBee ladder with the highpass
inside its feedback loop, the measured env-mod mapping, 4× oversampling with a
12th-order elliptic decimator.

It is vendored **unmodified except for two clearly-marked embedded patches**:

1. **`rosic_FourierTransformerRadix2.cpp` — no heap.** libDaisy's linker script
   leaves `.heap` empty, so `new`/`delete` would fail at runtime. The FFT is
   only used to render the wavetables at init, always at N = 2048, and there is
   one transformer per wavetable — so each one is handed a fixed workspace from
   a small static pool in SDRAM instead of allocating. Workspaces are *not*
   shared: `setDirection()` conjugates the twiddle table in place.
2. **`rosic_MipMappedWaveTable.cpp` — out-of-bounds write.** `initPrototypeTable()`
   looped to `tableLength+4` over a `tableLength` array, writing four doubles
   past the end. Harmless on a desktop, undefined behaviour here, and gcc warns.

The firmware also bypasses `Open303::noteOn()`, which pushes onto a `std::list`
(heap again). `mode_acid.cpp` subclasses `Open303` and drives the protected
trigger/slide/release path directly, with **float** note numbers so V/OCT is
continuous instead of quantised to semitones.

`Open303` is 422 kB — it lives in SDRAM, placement-new'd in `main()` after
`panel.Init()`, because an SDRAM object with a constructor hard-faults at boot
(the SDRAM controller isn't running until `hw.Init()`).

## Files

| file | what |
|------|------|
| `SuperSimpleOsc.cpp` | panel glue, mode manager, LEDs, V/OCT, arenas |
| `ti_voice.h` | the `Voice` interface + `Ctl` struct every mode receives |
| `ti_params.h` | catch-on-move knob bank (3 modes × 2 layers × 6 knobs) |
| `mode_drone.cpp` | **mode 1** — additive stack + wavefolder + coloured noise |
| `mode_acid.cpp` | **mode 2** — Open303 wrapper + control mapping |
| `mode_perc.cpp` | **mode 3** — FM pair + coloured noise + tone morph + phaser |
| `ti_noise.h` | brown/pink/white noise, shared by drone and perc |
| `open303/` | vendored Open303 DSP (MIT) |

Adding a mode = one `.cpp` implementing `ti::Voice` + a factory, an arena, and
one line in the `voices[]` table.

## Build / flash

```sh
make                # build
make program-dfu    # flash over USB (hold BOOT, tap RESET, release BOOT)
```

Boot check: both LEDs flash twice, then the STATE led shows the mode. If both
LEDs **alternate rapidly forever**, a voice didn't fit in its SDRAM arena —
raise `kAcidArena` / `kChordArena` / `kPercArena` in `SuperSimpleOsc.cpp`.

### ⚠ Flash space — read before adding modes 2 and 3

The build sits at **98.4% of the 128 kB internal flash** (~2 kB spare), and
about 88 kB of that is the fixed libDaisy/HAL/libm baseline that every Patch SM
firmware pays. `-Os` only buys back ~2 kB. It still flashes normally today, but
**the next real addition will overflow it.** The Makefile carries the switch
ready to uncomment.

The fix is the Daisy bootloader, which moves the app out of internal flash:

```sh
make program-boot           # once per module: flashes the Daisy bootloader
# then add to the Makefile, above the core include:
#   APP_TYPE = BOOT_SRAM    # ~480 kB of program space
make program-dfu            # flashes the app itself
```

Costs a ~2 s boot delay and the one-time bootloader flash. Nothing else in the
firmware changes. Worth doing before mode 2 lands.

## Tuning / calibration

- **V/OCT**: `kVoctSpan` (semitones across ±5 V) and `kVoctBase` (note at 0 V) at
  the top of `SuperSimpleOsc.cpp`. Tracking sharp/flat across octaves → trim
  `kVoctSpan`; a constant offset → `kVoctBase`, or just use FINE TUNE.
- **Mode ranges**: each engine keeps its constants in one block at the top of
  its own file. `mode_drone.cpp` — octave range, detune/drift depth, fold gain,
  spectral slope. `mode_acid.cpp` — cutoff, decay, drive, volume.
  `mode_perc.cpp` — decay range, the RATIO detent table, index taper, tone
  sweep and morph split points, pitch and FM sweep, click, phaser notch centres.
- **Knob takeover sensitivity**: `ParamBank::kCatch` in `ti_params.h`.

## Known / to watch on hardware

- **CPU load is unmeasured.** Open303 runs 4× oversampled in double precision;
  estimated 20–30% at 48 kHz/480 MHz, but that's arithmetic, not a measurement.
  The drone mode is far cheaper — one `sinf` per voice per sample.
- The drone's folder is smooth now, but it still isn't oversampled — heavy FOLD
  on a bright, many-partial stack can alias. DAMP is the immediate fix; `kFoldMax`
  is the constant.
- The hold-right layer is unassigned in acid mode. Six free slots.
- Drone gain staging is set so the worst case — three voices in phase, bright
  stack, brightness makeup applied — stays under 1.0 into the folder, which is
  what keeps FOLD at zero genuinely clean. If you raise `kBrightLift` or
  `kAmpSum`, drop `kVoiceGain` to match or FOLD stops having a clean end.
- Sweeping **AMP DECAY** while a note is ringing moves the envelope's phase
  boundaries and may click. It's a shift-layer control, so this is rare.
- Boot is slower than usual: the two wavetable mip-maps are FFT-rendered at
  init, before audio starts.
