# Super Simple Texture

Mutable Instruments **Beads** on the tissd panel (Daisy Patch SM).

The DSP is Emilie Gillet's original code, vendored from
[pichenettes/eurorack](https://github.com/pichenettes/eurorack) and compiled
almost untouched. What is new is the hardware layer: Beads has 12 pots,
4 buttons and 9 LEDs; this panel has 6 knobs, 2 buttons and 2 LEDs.

**Status: builds, never run on hardware.** Everything below is the intended
behaviour, not an observed one.

```
make                # build (bootloader build — see "Flash" below for the
make program-dfu    #  one-time bootloader install this needs first)
```

## Controls

Six knobs, three layers. Hold a button to reach a hidden layer; knobs use
catch-on-move, so nothing jumps when you change layer — a knob takes over
only once you turn it.

| panel knob | plain | hold LEFT | hold RIGHT |
|---|---|---|---|
| **MIX** (top) | **Density** | Feedback | Input gain (fully down = auto) |
| **TIME** | **Time** | Time attenurandomizer | Buffer: mono \| stereo |
| **FBK** | **Pitch** | Pitch attenurandomizer | — |
| **VERB** | **Shape** | Shape attenurandomizer | LPF jack → feedback amount |
| **SIZE** | **Size** | Size attenurandomizer | LPF jack → dry/wet amount |
| **LPF** | **Dry/wet** | Reverb | LPF jack → reverb amount |

The plain layer is Beads' five grain controls plus dry/wet. Hold LEFT puts
each attenurandomizer on the knob of the parameter it acts on. Hold RIGHT is
set-and-forget.

Power-on values of the hidden layers: feedback 0, all attenurandomizers at
noon (off), reverb 30%, gain auto, buffer mono, LPF jack → dry/wet only.

### Buttons

| gesture | does |
|---|---|
| tap LEFT | freeze on / off |
| tap RIGHT | seed leaves latched mode — RIGHT is now the SEED button: grains while held, tap tempo in delay mode |
| hold RIGHT 4 s | seed back to latched |
| hold RIGHT + tap LEFT | seed back to latched (quick way; Beads' SEED + FREEZE) |
| hold LEFT + tap RIGHT | next audio quality |

A press only counts as a tap if no knob was turned while it was down.

### Jacks

| jack | does |
|---|---|
| mix cv | density (above audio-rate densities: 1V/oct, as on Beads) |
| time cv | time |
| fbk cv | **pitch, 1V/oct** |
| verb cv | shape |
| size cv | size |
| lpf cv | Beads' assignable CV → feedback / dry-wet / reverb |
| clk_in | SEED |
| freeze_gate | FREEZE |
| clk_out | grain gate (Beads can only send this down its R output) |
| in L / R, out L / R | audio |

The six CV jacks line up one-to-one with Beads' six CV inputs.

### LEDs

| LED | shows |
|---|---|
| left | seed. Latched: lit, winks off per grain. Not latched: dark, lights per grain. Blinks while a layer is held (RIGHT layer blinks twice as fast). |
| right | freeze. After a quality change it counts the new setting out in blinks. Flickers faintly while auto-gain is listening. |
| both strobing | the processor is out of time — see "Flash". |

Quality blink count: **1** hi-fi digital (48 kHz, 16-bit — the default) ·
**2** cold digital (32 kHz, 12-bit) · **3** sunny tape (24 kHz, 12-bit) ·
**4** scorched cassette (24 kHz, µ-law, wow & flutter).

## What works as on Beads

Granular mode (latched / clocked / gated, density's three behaviours, the
clock divider and probability, audio-rate seed), delay mode (SIZE fully
clockwise; free-running, clocked and tap tempo; slicing when frozen; the
pitch shifter), all four qualities with their own limiting and reverb voicing,
feedback, reverb, auto and manual input gain, pitch knob notches.

## What is different, and why

- **No cable sensing.** Beads knows which jacks have a cable in them; this
  PCB has no switched jacks. Three consequences:
  - *Attenurandomizers* always control **internal** randomisation (noon =
    none, clockwise = uniform, counter-clockwise = peaky). A CV jack simply
    adds to its knob at full depth. Lost: attenuating a CV, and Beads'
    "CV-controlled amount of randomness".
  - *Seed* counts as patched from its first pulse until 8 s of silence
    (`kSeedTimeoutMs`). After pulling the clock cable, latched grains take
    8 s to come back.
  - *Mono/stereo* is a setting (hold RIGHT + TIME), not automatic. Mono
    records the L input only and doubles the buffer length.
- **Freeze toggles on release**, not on press: a press can't be told from
  the start of a hold, and guessing wrong would un-freeze a buffer you meant
  to keep. For tight timing use the freeze gate jack.
- **SIZE CV can't switch delay mode.** Only the knob does; CV sweeps grain
  size up to the edge and stops.
- **The assignable CV has three amounts** instead of a destination button —
  Beads' own "hold assign + turn" mode, made the only mode.
- **Scorched cassette runs the codec at 48 kHz** and downsamples by two (the
  Patch SM has no 24 kHz setting). This is upstream's own fallback path, but
  the real Beads clocks its converter at 24 kHz, which is part of that
  setting's hiss. Cold digital does switch the codec to 32 kHz, as on Beads.
- **Seed is sampled once per block** (4 kHz), so audio-rate seed tracking
  will be less steady than Beads' per-sample capture.
- **V/OCT is uncalibrated.** Readings within ±75 mV of zero are treated as
  zero (`kCvDeadband`) so an unpatched pitch jack doesn't detune. Trim
  `kVoctSpan` if tracking drifts.

## Left out

| | why |
|---|---|
| Wavetable synth mode | needs ~100 kB of tables; won't fit without the bootloader build. Also needs a way in — Beads enters it by sensing no audio cables. LEFT + RIGHT combos have room. |
| Saving settings across power cycles | not done yet; every hidden setting returns to its default at boot. |
| Buffer save/restore when frozen | Beads writes the frozen buffer to flash. |
| CV calibration procedure | see V/OCT above. |
| Input level meter | no LED for it. |
| Grain trigger on R output | replaced by the clk_out jack. |

## Flash

Built at `-O2` this is 147 kB — 16 kB more than the 128 kB internal flash —
so the Makefile builds for the Daisy bootloader (`APP_TYPE = BOOT_SRAM`): the
app is stored on the QSPI chip, copied into RAM at boot and run from there at
full speed, with 480 kB of space.

```
# once per module — hold BOOT, tap RESET, release BOOT, then:
BOOT_BIN=../../libDaisy/core/dsy_bootloader_v6_2-intdfu-10ms.bin make program-boot

# the firmware. The first time, the bootloader finds no app and waits:
make program-dfu

# later updates: power up with BOTH panel buttons held, then:
make program-dfu
```

Installing the bootloader overwrites whatever firmware is in internal flash.
To put a plain firmware (the delay, the osc) back on the module, flash it the
usual way; it replaces the bootloader.

The alternative is `OPT = -Os` with `APP_TYPE` commented out: 124.7 kB, fits
internal flash at 95% with no bootloader, but the grain code runs slower.

**CPU load has not been measured in either build.** If both LEDs strobe
together while it plays, a block overran 90% of its time slot.

## Layout

| | |
|---|---|
| `SuperSimpleTexture.cpp` | the panel: knob layers, buttons, CV scaling, LEDs, codec restarts |
| `texture_params.h` | catch-on-move knob bank |
| `texture_gain.h` | input gain stage, adapted from `beads/gain_control.cc` |
| `beads_dsp.cpp`, `beads_resources.cpp` | pull the upstream `.cc` files into the build |
| `beads/`, `stmlib/` | vendored, MIT, © Emilie Gillet |

Vendored from pichenettes/eurorack `f4cfa76` and stmlib `e3bd7c9`. Two local
changes, both in `beads/dsp/processor.{h,cc}` and marked `// tissd`:
`ENABLE_HARDWARE_24K` is switched off, and a `gate()` accessor exposes the
grain gate for the clk_out jack. A full checkout for reference lives at
`daisy/MIEurorack`.

The knob-to-function assignment is a block of constants at the top of
`SuperSimpleTexture.cpp`; rearranging the panel means editing those.
