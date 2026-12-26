# Tarab Tape Delay — Magnetic on the tissd panel

A port of **Magnetic** (the Max for Live Space Echo model, MIT licence) to
the 6-knob tissd / Super Simple Delay PCB. The tape system, preamp, output
stage, noise and flutter engines are ported from the six gen~ codeboxes inside
`Magnetic.amxd`, together with the Max-side maths that drives them. Function
names in the headers match the gen~ originals, so you can read the two side
by side.

This is a separate firmware from TissdDelay. TissdDelay is not modified.

## Signal flow (series: input -> tape -> spring -> out, dual mono)

```
in ─> PreAmps ─dry──────────────────────────────────────────────────┐
         │                                                          │
         ├─wet─> TAPE (+ hiss) ── 3 heads ─> MODE SELECTOR ─ echoes ─┤
         │                                              │           ├─> OutputStage ─> out
         └─wet──────────────────────────────────────────┴─> SPRING ─┘   (bass, DJ filter,
FlutterSource ─> tape heads, hiss wobble                                 mix, final sat)
NoiseSource   ─> tape input, spring input
```

The spring hears the input **and the echoes**, so the repeats are reverbed
too. In Magnetic it sat in parallel and only heard the input.

**Left and right never mix.** Every stage is dual mono: the left input only
reaches the left output, and the right only the right.
- *Spring:* two springs feed the left output and two the right. Magnetic
  summed L+R into all four.
- *Heads:* Magnetic's modes 6, 8, 9 and 11 play right-tape heads on the left
  output and vice versa (ping-pong). `DualMono()` in `magnetic_tape.h` moves
  each of those to the same head on the output's own tape channel, so each
  side's feedback loop stays on its own side.
- *Width:* fixed at 100 %, which is exactly no crosstalk. Magnetic's 50 %
  default blended about 38 % of each side into the other.

`MachineParams::cross = true` and `width = 0.5` bring back Magnetic's
cross-fed stereo; nothing on the panel sets them yet.

## Panel

The knob names below are the ones printed on the delay panel.

| knob (+CV) | base | hold **B** + turn (no CV) |
|---|---|---|
| MIX  | Mix, dry/wet | Input drive 0–200 % (noon = 100 %) |
| TIME | Repeat rate 10 ms–2.5 s (head 1), or a clock division | Wow & flutter (25 %) |
| FBK  | Feedback: repeats always die away up to 85 % of the knob (longer and longer tails), and only the last 15 % runs away, on every Style, Mode and Character | Character (25 %) |
| VERB | Spring level, off → +15 dB (0 dB at ⅔) | Tape hiss (50 %) |
| SIZE | **Mode selector 5–12** (8 detents) | Style: Lo-Fi · 201 · Old · Dark (201) |
| LPF  | DJ filter on the echoes and spring: left = low-pass (20 kHz → 80 Hz), right = high-pass (20 Hz → 7 kHz), noon = off | Bass −15…+15 dB |

The values in brackets are the defaults. They are also Magnetic's own defaults.

**Mode selector**, as on the RE-201: heads sit at D, 2D and 3D. The knob
covers modes 5–12, eight detents of equal width (fully left = 5, fully
right = 12):

| 5 | 6 | 7 | 8 | 9 | 10 | 11 | 12 |
|---|---|---|---|---|---|---|---|
| H1+R | H2+R | H3+R | H1+H2+R | H2+H3+R | H1+H3+R | all+R | R only |

Magnetic's modes 1–4 (H1, H2, H3, H2+H3 with the spring out of the circuit)
are left off the knob: they are modes 5, 6, 7 and 9 with VERB at zero, and
leaving them off gives each mode twice the travel.
The ±404-sample head offsets in modes 6 and 7 are kept, each on its own
channel. Turning or CV-ing the selector morphs
between modes in about 15 ms, with no clicks.

**Feedback taming** (panel additions, not in Magnetic):
- *Knob scaling.* Where Magnetic's loop tips into endless repeats depends on
  Style, Mode and Character (anywhere from about 50 % to 96 % of the knob).
  `kTip` in `TarabTapeDelay.cpp` holds the measured tipping point per Style
  and Mode, scaled for Character, so the tip always sits at 85 % of the knob.
  The top of the knob is 125 % of the tip.
- *Thinning.* Each pass through the loop goes through a one-pole low cut at
  120 Hz and high cut at 7 kHz (`kThinHpHz`, `kThinLpHz` in
  `magnetic_tape.h`), so repeats get thinner instead of piling up low-end
  mud. It's off in Hold, so held loops don't degrade.

**Styles** each change four things together:
- the trap-filter topology
- the loop saturator
- the flutter recording
- the hiss profile

| style | loop filters | loop saturator | final sat |
|---|---|---|---|
| Lo-Fi | pole/zero LP → flipped resonant lores HP | cubic | tanh |
| 201   | one-pole LP (darker on long repeats) → 'wrong' HP | tanh | tanh |
| Old   | Sallen-Key LP → 'wrong' one-pole HP | polynomial | polysat |
| Dark  | Sallen-Key LP → Sallen-Key HP → passive sat | parabolic | polysat |

| control | function |
|---|---|
| **A** tap | **Hold** on/off: the infinite tape loop. Input mutes, the loop runs at unity, and saturation, filters and wow fade out |
| **A** press-and-hold (>0.4 s) | Hold only while the button is held |
| **B** tap | Reverse on/off (Magnetic's 'Loop' reverse) |
| **B** double-tap | **Clear**: empties the tape loop and the springs, a reset for built-up feedback. Takes about 0.35 s; the state LED stays on while it clears |
| **B** hold 0.8 s, no knob turned, then release | next spring: Dub → Dark → Metal → Shiny. The state LED goes solid when this is armed |
| clk_in | 4 PPQN clock. TIME snaps to divisions from 1/32 to 2 bars. When the clock stops, the time stays put until TIME is moved |
| freeze_gate | Hold while high. It only works once the jack has read low after boot, so a stuck jack can't mute the module |
| clk_out | pulse at the head-1 repeat period |
| LED time | blinks at the repeat period. In reverse the blink is inverted |
| LED state | on = Hold. Flickers while B is held. Blinks 1–4 times to show the spring or style when you change it. Winks on each Mode detent |

## Differences from Magnetic, and why

- **Reverb.** Magnetic convolves with 16 recorded IRs, which are 6 s stereo files.
  That's too much CPU next to the tape model. Instead, `magnetic_spring.h` is a
  dispersive spring tank after Välimäki/Parker/Abel (JAES 2010). It uses
  stretched-allpass chirps in four spring loops, and its four voicings are named
  after Magnetic's spring menu. Their decay times were tuned against measurements
  of the real IRs:

  | | 100–400 Hz | 0.4–1.5 kHz | 1.5–4 kHz | 4–8 kHz |
  |---|---|---|---|---|
  | Magnetic "Dub Spring" IR | 3.05 s | 3.19 | 2.81 | 2.23 |
  | Tarab Dub | 2.96 s | 2.96 | 2.66 | 2.16 |
  | Magnetic "Dark Spring" IR | 3.25 s | 2.99 | 2.83 | 2.42 |
  | Tarab Dark | 3.00 s | 2.91 | 2.40 | 1.95 |

  Plates, halls and the FX IRs are not ported.
- **Flutter** uses Magnetic's **real recordings** (Tilliander's wow samples). They
  are decimated to the lowest rate that keeps their content, cut to about 7 s
  loops with crossfaded seams, and stored as int8 (17 KB, `tarab_tables.h`).
  They play back the way gen~ FlutterSource does.
- **Hiss.** The 210 s of recorded tape noise is replaced by a **fitted model of
  each of the 7 profiles**. Each model is:
  - noise through an all-pole fit of the recorded spectrum
  - a fitted high-pass
  - the profile's measured motor-whine partials (450 / 550 / 850 Hz …)
  - AM for the two worn-tape profiles

  The fit is within about ±3 dB in most bands. The model is read by a
  variable-speed head, so the hiss still pitches with tape speed as in the
  original. Everything after the read is a line-by-line port.
- **Heads 2 and 3** read the one tape at 2D/3D instead of cascading two extra
  1 s delay lines. The flutter-offset arithmetic is the same, and head 1 can
  go to 2.5 s instead of 1 s.
- **Click-free transitions.** Mode, Hold, reverse and style changes crossfade.
  gen~ hard-switches them, synchronising Hold to the loop point and gating the
  loop with a trapezoid.
- **Reverse** uses two sin²-windowed heads per playback head, so there's no
  per-loop level dip. Feedback in reverse comes from the forward head through
  the '201' filters, as in gen~.
- **Mode 11 in Hold.** gen~'s `hscale(2)` = 1.25 puts mode 11's left Hold loop
  at 1.167, the only Hold sum above unity. The host test showed held loops
  creeping up about 0.6 dB/s, so it is normalised to unity here.
- **Fixed settings.** Processing quality is fixed at '1x' (Magnetic's default),
  reverb routing is series (input + echoes into the spring, a panel change),
  and width is 100 % (no crosstalk; Magnetic's default is 50 %). The
  bass-management curve and the shelf-gain compensation follow the Max patch
  approximately.

## Files

| file | what |
|---|---|
| `TarabTapeDelay.cpp` | panel: knob layers, buttons, gates, clock, LEDs |
| `magnetic_machine.h` | whole signal path + Max-side parameter maths |
| `magnetic_tape.h` | gen~ `Tape`: heads, mode selector, styles, Hold, reverse |
| `magnetic_io.h` | gen~ `PreAmps` + `outputStageAndSaturation` + `add_fix` |
| `magnetic_mechanics.h` | gen~ `FlutterSource` + `NoiseSource` |
| `magnetic_spring.h` | spring tank |
| `magnetic_dsp.h` | the gen~ function library (sats, filters, smoothers) |
| `tarab_tables.h` | **generated**: flutter banks + hiss model |
| `tools/gen_tables.py` | regenerates `tarab_tables.h` straight from the .amxd |
| `tools/host_render.cpp` | runs the same DSP on the computer: tests and demo WAVs |

None of the DSP headers depend on libDaisy or DaisySP, so they compile
unchanged on the host.

## Build / flash

```sh
make                 # 117 kB = 89.6 % of internal flash, BOOT_NONE
make program-dfu     # BOOT held, tap RESET, release BOOT
```

The 4.2 MB tape lives in SDRAM. Everything else is in internal SRAM.

**CPU load.** Set `#define TARAB_CPU_LOG 1` in `TarabTapeDelay.cpp` and the
module prints its average and peak audio CPU load once a second over USB
serial. With that on, the build is at 99 % of flash.

## Host tests

```sh
c++ -O2 -std=c++17 -I. tools/host_render.cpp -o /tmp/host_render
/tmp/host_render /tmp/renders      # prints tests, writes demo + IR WAVs

# regenerate the tables (needs numpy + scipy):
python3 tools/gen_tables.py "/path/to/Magnetic.amxd" tarab_tables.h
```

Results at the time of writing:
- **Stability:** no NaN/Inf and peaks ≤ −0 dBFS across all 12 modes × 4 styles
  × 80/100/130 % intensity, and while sweeping every gesture mid-stream.
- **130 % intensity:** self-oscillates and is bounded by the saturator.
- **Hold:** holds level (±0.5 dB over 8 s) in every mode.
- **Noise floor at defaults:** −64 dBFS. Noise 25 %: −72 dBFS. Noise 0: silent.
- **Reverse:** verified to play a chirp backwards at exactly 1×.

## Status / tuning candidates

**Not yet flashed or heard on hardware.** Check these first:

- **CPU load.** Use `TARAB_CPU_LOG`. The worst case is mode 11 + reverse:
  27 Hermite reads per channel plus 96 spring allpasses per sample.
- **Input level.** Eurorack signals are hotter than a DAW track, and Magnetic's
  preamp tanh colours the dry path too. If MIX fully counter-clockwise sounds
  squashed, add a trim before the machine.
- **Hiss level** at the 50 % default.
- **Spring character.** The decay times are measured, the chirp is not yet
  listened to. The voicing constants are in `SpringTank::VoiceOf`.
- **VERB taper** (0 dB at ⅔ travel) and the **TIME curve**
  (10 + 2490·t^2.5 ms, about 450 ms at noon).
