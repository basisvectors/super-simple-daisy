# Tarab Instruments tissd PCB: panel layout

Physical layout, labels, Daisy Patch SM pins and firmware behaviour of the
tissd front panel, in one file for Claude sessions. Use it to draw the panel,
show which control does what, or build an interactive control view whose
positions match the hardware.

**Two prints share the same holes.** Pick the one on the module you are
describing:

| print | artwork | knob labels | branding | used with |
|---|---|---|---|---|
| **general** | `SSD panel general.svg` | numbers 1–6 | supersimple daisy | SuperSimpleOsc, SuperSimpleTexture, any non-delay firmware |
| **delay** | `SSD panel.svg` | mix, time, fbk, verb, size, lpf | supersimple delay | TissdDelay |

The firmware names (`MIX`, `TIME`, ... in `tissd.h`) are the delay print's
words; on the general print they are knobs 1–6 in reading order.

Sources: hole positions from `tissd/hardware/panel v3 - Body1.dxf`, delay print
from `tissd/hardware/SSD panel.svg`, general print measured from a render of
`tissd/hardware/SSD panel general.svg` (its text is outlined, so positions are
good to about ±0.3 mm), pins from `tissd/readme.md` and `tissd/tissd.h`,
behaviour from `tissd/TissdDelay/README.md`.

## Coordinate system

- Units are **millimetres**. Origin is the **top-left corner** of the panel, x to
  the right, y **down** (same as SVG).
- Panel is **50.95 × 128.65 mm**: 10 HP Eurorack, 3U.
- Every x/y below is the **centre** of the hole or label.
- Layout from top to bottom: knobs in rows of **1, 2, 3**, then jacks in rows of
  **3, 5, 5**. The two LEDs sit at the top corners between the first two knob rows,
  and the two buttons sit at the left and right edges between the second and third
  knob rows.

## Look (from the built module)

- Mirror-finish black panel, white monospace print (light weight for labels,
  extra-bold for the branding and the cat).
- Knobs: black Davies 1900H-style (fluted skirt Ø ~10.6 mm, flat top with a white
  pointer line). Range −135° to +135°, 0° = pointer straight up.
- Buttons: red square caps (~4.6 mm) in diamond-shaped panel holes.
- Jacks: 3.5 mm Thonkiconn-style, bright steel nuts.
- LEDs: 3 mm red, in small holes under the clock and snowflake icons.
- Rail slots: 4 oval slots, 2 at the top and 2 at the bottom.

## Knobs

Each knob is summed with the CV jack of the same parameter: `panel.Value(P)` =
knob + CV clamped 0..1; `panel.Knob(P)` = knob only; `panel.Cv(P)` = jack only (−1..1).

| id | general print | delay print | x mm | y mm | hole Ø mm | Daisy pin | pin name | tissd.h | function (TissdDelay) |
|---|---|---|---|---|---|---|---|---|---|
| `knob-mix` | 1 | mix | 25.48 | 15.12 | 7.6 | A2 | ADC_9 | `Value(MIX)` | delay dry/wet |
| `knob-time` | 2 | time | 15.23 | 36.62 | 7.6 | C8 | CV_7 | `Value(TIME)` | delay time 10 ms–5 s; clock divider when clocked; stutter slice length |
| `knob-fbk` | 3 | fbk | 35.73 | 36.62 | 7.6 | C9 | CV_8 | `Value(FBK)` | feedback up to 120 % (self-oscillates, saturator-bounded) |
| `knob-verb` | 4 | verb | 10.23 | 60.12 | 7.6 | A3 | ADC_10 | `Value(VERB)` | reverb dry/wet |
| `knob-size` | 5 | size | 25.48 | 60.12 | 7.6 | D9 | ADC_11 | `Value(SIZE)` | reverb size |
| `knob-lpf` | 6 | lpf | 40.73 | 60.12 | 7.6 | D8 | ADC_12 | `Value(LPF)` | tape loop tone 400 Hz–18 kHz |

## Buttons

| id | general print | delay print | x mm | y mm | hole Ø mm | Daisy pin | pin name | tissd.h | function (TissdDelay) |
|---|---|---|---|---|---|---|---|---|---|
| `button-a` | (none) | a | 5.23 | 49.80 | 5.35 | D10 | SPI_SCK | `button_a` | hold: feedback swell (dub-style, input keeps writing) |
| `button-b` | (none) | b | 45.73 | 49.80 | 5.35 | D1 | SPI_NSS | `button_b` | tap: plate ⇄ shimmer reverb; hold 500 ms + release: reverse toggle; hold + turn size: reverb L/R cross-blend |

## LEDs

| id | general print | delay print | x mm | y mm | hole Ø mm | Daisy pin | pin name | tissd.h | function (TissdDelay) |
|---|---|---|---|---|---|---|---|---|---|
| `led-time` | ⏲ (clock icon) | ⏲ (clock icon) | 5.25 | 29.95 | 2.94 | B7 | I2C1_SCL | `SetLedTime()` | blinks at delay period (90 % duty while reverse is on) |
| `led-freeze` | ❅ (snowflake icon) | ❅ (snowflake icon) | 45.75 | 29.95 | 2.94 | B8 | I2C1_SDA | `SetLedFreeze()` | fast blink while stuttering; otherwise on = shimmer engaged |

## Jacks

On the general print each CV jack carries the number of its knob, so the CV
row reads **2 3 1 4 5** and the lpf jack is **6**. On the delay print the
**time**, **fbk** and **mix** jack labels repeat the knob labels (their ids end
in `_cv` to keep them unique), and **rMix** and **rSize** are the CV inputs for
the **verb** and **size** knobs.

| id | general print | delay print | x mm | y mm | hole Ø mm | Daisy pin | pin name | tissd.h | function (TissdDelay) |
|---|---|---|---|---|---|---|---|---|---|
| `jack-clk_in` | gIn1 | clk_in | 5.73 | 85.40 | 6.35 | B10 | GATE_IN_1 | `ClkIn() / ClkInTrig()` | 4 PPQN clock in; TIME becomes a divider (1/32 … 4 bars) |
| `jack-freeze_gate` | gIn2 | freeze_gate | 25.73 | 85.40 | 6.35 | B9 | GATE_IN_2 | `FreezeGate()` | stutter while high: loops the last [delay time] of tape |
| `jack-lpf_cv` | 6 | lpf_cv | 45.73 | 85.40 | 6.35 | C2 | CV_4 | `Cv(LPF)` | CV for lpf (sums with knob) |
| `jack-time_cv` | 2 | time | 5.73 | 98.00 | 6.35 | C5 | CV_1 | `Cv(TIME)` | CV for time (sums with knob) |
| `jack-fbk_cv` | 3 | fbk | 15.73 | 98.00 | 6.35 | C4 | CV_2 | `Cv(FBK)` | CV for fbk (sums with knob) |
| `jack-mix_cv` | 1 | mix | 25.73 | 98.00 | 6.35 | C3 | CV_3 | `Cv(MIX)` | CV for mix (sums with knob) |
| `jack-rmix_cv` | 4 | rMix | 35.73 | 98.00 | 6.35 | C6 | CV_5 | `Cv(VERB)` | CV for verb (sums with knob) |
| `jack-rsize_cv` | 5 | rSize | 45.73 | 98.00 | 6.35 | C7 | CV_6 | `Cv(SIZE)` | CV for size (sums with knob) |
| `jack-inL` | inL | inL | 5.73 | 112.40 | 6.35 | B4 | AUDIO_IN_L | `audio in[0]` | left audio in |
| `jack-inR` | inR | inR | 15.73 | 112.40 | 6.35 | B3 | AUDIO_IN_R | `audio in[1]` | right audio in |
| `jack-clk_out` | gOut | clk_out | 25.73 | 112.40 | 6.35 | B5 | GATE_OUT_1 | `SetClkOut()` | pulse at delay period, 10 % duty |
| `jack-outL` | outL | outL | 35.73 | 112.40 | 6.35 | B2 | AUDIO_OUT_L | `audio out[0]` | left audio out |
| `jack-outR` | outR | outR | 45.73 | 112.40 | 6.35 | B1 | AUDIO_OUT_R | `audio out[1]` | right audio out |

## Printed artwork

### General print (`SSD panel general.svg`)

Knob numbers sit **above** the top two knob rows (1, 2, 3) and **below** the
bottom row (4, 5, 6). Jack labels sit about 6 mm below their jack. The buttons
are not labelled.

| text | x mm | y mm | size mm | weight | anchor |
|---|---|---|---|---|---|
| `1` | 25.5 | 6.3 | 3.9 | light | middle |
| `2` | 15.6 | 27.9 | 3.9 | light | middle |
| `3` | 35.6 | 27.9 | 3.9 | light | middle |
| `⏲` | 4.8 | 25.3 | 3.6 | light | middle |
| `❅` | 45.2 | 25.3 | 3.6 | light | middle |
| `/.\_/*\` | 25.5 | 47.2 | 2.6 | bold | middle |
| `(  o.o  )` | 25.5 | 49.6 | 2.6 | bold | middle |
| `>  ^  <` | 25.5 | 51.8 | 2.6 | bold | middle |
| `4` | 10.2 | 69.1 | 3.9 | light | middle |
| `5` | 25.5 | 69.1 | 3.9 | light | middle |
| `6` | 40.8 | 69.1 | 3.9 | light | middle |
| `tarab` | 2.8 | 74.1 | 2.7 | bold | start |
| `instruments` | 2.8 | 77.0 | 2.7 | bold | start |
| `supersimple` | 48.8 | 74.1 | 2.7 | bold | end |
| `daisy` | 48.8 | 77.0 | 2.7 | bold | end |
| `gIn1` | 5.73 | 91.2 | 2.5 | light | middle |
| `gIn2` | 25.73 | 91.2 | 2.5 | light | middle |
| `6` | 45.73 | 91.2 | 2.5 | light | middle |
| `2` | 5.73 | 104.7 | 2.5 | light | middle |
| `3` | 15.73 | 104.7 | 2.5 | light | middle |
| `1` | 25.73 | 104.7 | 2.5 | light | middle |
| `4` | 35.73 | 104.7 | 2.5 | light | middle |
| `5` | 45.73 | 104.7 | 2.5 | light | middle |
| `inL` | 5.73 | 118.4 | 2.5 | light | middle |
| `inR` | 15.73 | 118.4 | 2.5 | light | middle |
| `gOut` | 25.73 | 118.4 | 2.5 | light | middle |
| `outL` | 35.73 | 118.4 | 2.5 | light | middle |
| `outR` | 45.73 | 118.4 | 2.5 | light | middle |

### Delay print (`SSD panel.svg`)

| text | x mm | y mm | size mm | weight | anchor |
|---|---|---|---|---|---|
| `mix` | 25.5 | 21.6 | 3.9 | light | middle |
| `time` | 15.4 | 43.2 | 3.9 | light | middle |
| `fbk` | 35.9 | 43.2 | 3.9 | light | middle |
| `a` | 5.3 | 43.2 | 3.9 | light | middle |
| `b` | 45.8 | 43.2 | 3.9 | light | middle |
| `verb` | 10.2 | 66.7 | 3.9 | light | middle |
| `size` | 25.6 | 66.7 | 3.9 | light | middle |
| `lpf` | 40.8 | 66.7 | 3.9 | light | middle |
| `⏲` | 5.35 | 25.2 | 3.6 | light | middle |
| `❅` | 45.8 | 25.2 | 3.6 | light | middle |
| `/\_/\` | 25.6 | 46.8 | 2.6 | bold | middle |
| `( o.o )` | 25.6 | 49.5 | 2.6 | bold | middle |
| `>  ^  <` | 25.6 | 52.1 | 2.6 | bold | middle |
| `tarab` | 2.8 | 74.3 | 2.7 | bold | start |
| `instruments` | 2.8 | 77.1 | 2.7 | bold | start |
| `supersimple` | 48.9 | 74.3 | 2.7 | bold | end |
| `delay` | 48.9 | 77.1 | 2.7 | bold | end |
| `clk_in` | 5.73 | 91.1 | 2.5 | light | middle |
| `freeze_gate` | 25.73 | 91.1 | 2.1 | light | middle |
| `lpf_cv` | 45.73 | 91.1 | 2.5 | light | middle |
| `time` | 5.73 | 104.7 | 3.0 | light | middle |
| `fbk` | 15.73 | 104.7 | 3.0 | light | middle |
| `mix` | 25.73 | 104.7 | 3.0 | light | middle |
| `rMix` | 35.73 | 104.7 | 3.0 | light | middle |
| `rSize` | 45.73 | 104.7 | 2.5 | light | middle |
| `inL` | 5.73 | 118.5 | 3.0 | light | middle |
| `inR` | 15.73 | 118.5 | 3.0 | light | middle |
| `clk_out` | 25.73 | 118.5 | 2.1 | light | middle |
| `outL` | 35.73 | 118.5 | 3.0 | light | middle |
| `outR` | 45.73 | 118.5 | 3.0 | light | middle |

Knob and button labels sit about 6.6 mm **below** their control (mix is the only
label under the top knob). Jack labels sit about 6 mm **below** their jack.

Rail slots (4.8 × 2.5 mm, rounded): (7.58, 3.08), (43.38, 3.08), (7.58, 125.58), (43.38, 125.58)

## Reference SVG

Drop-in drawing of the panel at true scale (1 user unit = 1 mm), with the
**delay** print. For the general print, keep every shape and swap the `<text>`
elements for the General print table above. Every control
has the `id` from the tables plus `data-pin`, `data-pin-name` and
`data-firmware`, so a page can find a control, highlight it, or rotate a knob
with `transform="rotate(angle cx cy)"` (cx, cy are in `data-cx` / `data-cy`).

```svg
<svg id="ssd-panel" xmlns="http://www.w3.org/2000/svg" viewBox="0 0 50.95 128.65" width="50.95mm" height="128.65mm" font-family="ui-monospace, Menlo, monospace">
  <rect id="panel" width="50.95" height="128.65" rx="0.6" fill="#111113"/>
  <rect class="slot" x="5.18" y="1.83" width="4.8" height="2.5" rx="1.25" fill="#ffffff"/>
  <rect class="slot" x="40.98" y="1.83" width="4.8" height="2.5" rx="1.25" fill="#ffffff"/>
  <rect class="slot" x="5.18" y="124.33" width="4.8" height="2.5" rx="1.25" fill="#ffffff"/>
  <rect class="slot" x="40.98" y="124.33" width="4.8" height="2.5" rx="1.25" fill="#ffffff"/>
  <g id="knob-mix" class="knob" data-pin="A2" data-pin-name="ADC_9" data-firmware="Value(MIX)" data-cx="25.48" data-cy="15.12" transform="rotate(0 25.48 15.12)"><circle cx="25.48" cy="15.12" r="5.3" fill="#151516" stroke="#000" stroke-width="0.8" stroke-dasharray="0.42 0.42"/><circle cx="25.48" cy="15.12" r="3.95" fill="#1c1c1e" stroke="#000" stroke-width="0.25"/><rect x="25.2" y="11.72" width="0.56" height="3.1" rx="0.2" fill="#f2f2f2"/></g>
  <g id="knob-time" class="knob" data-pin="C8" data-pin-name="CV_7" data-firmware="Value(TIME)" data-cx="15.23" data-cy="36.62" transform="rotate(0 15.23 36.62)"><circle cx="15.23" cy="36.62" r="5.3" fill="#151516" stroke="#000" stroke-width="0.8" stroke-dasharray="0.42 0.42"/><circle cx="15.23" cy="36.62" r="3.95" fill="#1c1c1e" stroke="#000" stroke-width="0.25"/><rect x="14.95" y="33.22" width="0.56" height="3.1" rx="0.2" fill="#f2f2f2"/></g>
  <g id="knob-fbk" class="knob" data-pin="C9" data-pin-name="CV_8" data-firmware="Value(FBK)" data-cx="35.73" data-cy="36.62" transform="rotate(0 35.73 36.62)"><circle cx="35.73" cy="36.62" r="5.3" fill="#151516" stroke="#000" stroke-width="0.8" stroke-dasharray="0.42 0.42"/><circle cx="35.73" cy="36.62" r="3.95" fill="#1c1c1e" stroke="#000" stroke-width="0.25"/><rect x="35.45" y="33.22" width="0.56" height="3.1" rx="0.2" fill="#f2f2f2"/></g>
  <g id="knob-verb" class="knob" data-pin="A3" data-pin-name="ADC_10" data-firmware="Value(VERB)" data-cx="10.23" data-cy="60.12" transform="rotate(0 10.23 60.12)"><circle cx="10.23" cy="60.12" r="5.3" fill="#151516" stroke="#000" stroke-width="0.8" stroke-dasharray="0.42 0.42"/><circle cx="10.23" cy="60.12" r="3.95" fill="#1c1c1e" stroke="#000" stroke-width="0.25"/><rect x="9.95" y="56.72" width="0.56" height="3.1" rx="0.2" fill="#f2f2f2"/></g>
  <g id="knob-size" class="knob" data-pin="D9" data-pin-name="ADC_11" data-firmware="Value(SIZE)" data-cx="25.48" data-cy="60.12" transform="rotate(0 25.48 60.12)"><circle cx="25.48" cy="60.12" r="5.3" fill="#151516" stroke="#000" stroke-width="0.8" stroke-dasharray="0.42 0.42"/><circle cx="25.48" cy="60.12" r="3.95" fill="#1c1c1e" stroke="#000" stroke-width="0.25"/><rect x="25.2" y="56.72" width="0.56" height="3.1" rx="0.2" fill="#f2f2f2"/></g>
  <g id="knob-lpf" class="knob" data-pin="D8" data-pin-name="ADC_12" data-firmware="Value(LPF)" data-cx="40.73" data-cy="60.12" transform="rotate(0 40.73 60.12)"><circle cx="40.73" cy="60.12" r="5.3" fill="#151516" stroke="#000" stroke-width="0.8" stroke-dasharray="0.42 0.42"/><circle cx="40.73" cy="60.12" r="3.95" fill="#1c1c1e" stroke="#000" stroke-width="0.25"/><rect x="40.45" y="56.72" width="0.56" height="3.1" rx="0.2" fill="#f2f2f2"/></g>
  <rect id="button-a" class="button" data-pin="D10" data-pin-name="SPI_SCK" data-firmware="button_a" x="2.93" y="47.5" width="4.6" height="4.6" rx="0.5" fill="#e2361b"/>
  <rect id="button-b" class="button" data-pin="D1" data-pin-name="SPI_NSS" data-firmware="button_b" x="43.43" y="47.5" width="4.6" height="4.6" rx="0.5" fill="#e2361b"/>
  <circle id="led-time" class="led" data-pin="B7" data-pin-name="I2C1_SCL" data-firmware="SetLedTime()" cx="5.25" cy="29.95" r="1.4" fill="#3a0805"/>
  <circle id="led-freeze" class="led" data-pin="B8" data-pin-name="I2C1_SDA" data-firmware="SetLedFreeze()" cx="45.75" cy="29.95" r="1.4" fill="#3a0805"/>
  <g id="jack-clk_in" class="jack" data-pin="B10" data-pin-name="GATE_IN_1" data-firmware="ClkIn() / ClkInTrig()"><circle cx="5.73" cy="85.4" r="3" fill="#b9bcc0"/><circle cx="5.73" cy="85.4" r="1.55" fill="#050505"/></g>
  <g id="jack-freeze_gate" class="jack" data-pin="B9" data-pin-name="GATE_IN_2" data-firmware="FreezeGate()"><circle cx="25.73" cy="85.4" r="3" fill="#b9bcc0"/><circle cx="25.73" cy="85.4" r="1.55" fill="#050505"/></g>
  <g id="jack-lpf_cv" class="jack" data-pin="C2" data-pin-name="CV_4" data-firmware="Cv(LPF)"><circle cx="45.73" cy="85.4" r="3" fill="#b9bcc0"/><circle cx="45.73" cy="85.4" r="1.55" fill="#050505"/></g>
  <g id="jack-time_cv" class="jack" data-pin="C5" data-pin-name="CV_1" data-firmware="Cv(TIME)"><circle cx="5.73" cy="98.0" r="3" fill="#b9bcc0"/><circle cx="5.73" cy="98.0" r="1.55" fill="#050505"/></g>
  <g id="jack-fbk_cv" class="jack" data-pin="C4" data-pin-name="CV_2" data-firmware="Cv(FBK)"><circle cx="15.73" cy="98.0" r="3" fill="#b9bcc0"/><circle cx="15.73" cy="98.0" r="1.55" fill="#050505"/></g>
  <g id="jack-mix_cv" class="jack" data-pin="C3" data-pin-name="CV_3" data-firmware="Cv(MIX)"><circle cx="25.73" cy="98.0" r="3" fill="#b9bcc0"/><circle cx="25.73" cy="98.0" r="1.55" fill="#050505"/></g>
  <g id="jack-rmix_cv" class="jack" data-pin="C6" data-pin-name="CV_5" data-firmware="Cv(VERB)"><circle cx="35.73" cy="98.0" r="3" fill="#b9bcc0"/><circle cx="35.73" cy="98.0" r="1.55" fill="#050505"/></g>
  <g id="jack-rsize_cv" class="jack" data-pin="C7" data-pin-name="CV_6" data-firmware="Cv(SIZE)"><circle cx="45.73" cy="98.0" r="3" fill="#b9bcc0"/><circle cx="45.73" cy="98.0" r="1.55" fill="#050505"/></g>
  <g id="jack-inL" class="jack" data-pin="B4" data-pin-name="AUDIO_IN_L" data-firmware="audio in[0]"><circle cx="5.73" cy="112.4" r="3" fill="#b9bcc0"/><circle cx="5.73" cy="112.4" r="1.55" fill="#050505"/></g>
  <g id="jack-inR" class="jack" data-pin="B3" data-pin-name="AUDIO_IN_R" data-firmware="audio in[1]"><circle cx="15.73" cy="112.4" r="3" fill="#b9bcc0"/><circle cx="15.73" cy="112.4" r="1.55" fill="#050505"/></g>
  <g id="jack-clk_out" class="jack" data-pin="B5" data-pin-name="GATE_OUT_1" data-firmware="SetClkOut()"><circle cx="25.73" cy="112.4" r="3" fill="#b9bcc0"/><circle cx="25.73" cy="112.4" r="1.55" fill="#050505"/></g>
  <g id="jack-outL" class="jack" data-pin="B2" data-pin-name="AUDIO_OUT_L" data-firmware="audio out[0]"><circle cx="35.73" cy="112.4" r="3" fill="#b9bcc0"/><circle cx="35.73" cy="112.4" r="1.55" fill="#050505"/></g>
  <g id="jack-outR" class="jack" data-pin="B1" data-pin-name="AUDIO_OUT_R" data-firmware="audio out[1]"><circle cx="45.73" cy="112.4" r="3" fill="#b9bcc0"/><circle cx="45.73" cy="112.4" r="1.55" fill="#050505"/></g>
  <text x="25.5" y="21.6" font-size="3.9" text-anchor="middle" dominant-baseline="central" fill="#ececec" font-weight="300">mix</text>
  <text x="15.4" y="43.2" font-size="3.9" text-anchor="middle" dominant-baseline="central" fill="#ececec" font-weight="300">time</text>
  <text x="35.9" y="43.2" font-size="3.9" text-anchor="middle" dominant-baseline="central" fill="#ececec" font-weight="300">fbk</text>
  <text x="5.3" y="43.2" font-size="3.9" text-anchor="middle" dominant-baseline="central" fill="#ececec" font-weight="300">a</text>
  <text x="45.8" y="43.2" font-size="3.9" text-anchor="middle" dominant-baseline="central" fill="#ececec" font-weight="300">b</text>
  <text x="10.2" y="66.7" font-size="3.9" text-anchor="middle" dominant-baseline="central" fill="#ececec" font-weight="300">verb</text>
  <text x="25.6" y="66.7" font-size="3.9" text-anchor="middle" dominant-baseline="central" fill="#ececec" font-weight="300">size</text>
  <text x="40.8" y="66.7" font-size="3.9" text-anchor="middle" dominant-baseline="central" fill="#ececec" font-weight="300">lpf</text>
  <text x="5.35" y="25.2" font-size="3.6" text-anchor="middle" dominant-baseline="central" fill="#ececec" font-weight="300">⏲</text>
  <text x="45.8" y="25.2" font-size="3.6" text-anchor="middle" dominant-baseline="central" fill="#ececec" font-weight="300">❅</text>
  <text x="25.6" y="46.8" font-size="2.6" text-anchor="middle" dominant-baseline="central" fill="#ececec" font-weight="800">/\_/\</text>
  <text x="25.6" y="49.5" font-size="2.6" text-anchor="middle" dominant-baseline="central" fill="#ececec" font-weight="800">( o.o )</text>
  <text x="25.6" y="52.1" font-size="2.6" text-anchor="middle" dominant-baseline="central" fill="#ececec" font-weight="800">&gt;  ^  &lt;</text>
  <text x="2.8" y="74.3" font-size="2.7" text-anchor="start" dominant-baseline="central" fill="#ececec" font-weight="800">tarab</text>
  <text x="2.8" y="77.1" font-size="2.7" text-anchor="start" dominant-baseline="central" fill="#ececec" font-weight="800">instruments</text>
  <text x="48.9" y="74.3" font-size="2.7" text-anchor="end" dominant-baseline="central" fill="#ececec" font-weight="800">supersimple</text>
  <text x="48.9" y="77.1" font-size="2.7" text-anchor="end" dominant-baseline="central" fill="#ececec" font-weight="800">delay</text>
  <text x="5.73" y="91.1" font-size="2.5" text-anchor="middle" dominant-baseline="central" fill="#ececec" font-weight="300">clk_in</text>
  <text x="25.73" y="91.1" font-size="2.1" text-anchor="middle" dominant-baseline="central" fill="#ececec" font-weight="300">freeze_gate</text>
  <text x="45.73" y="91.1" font-size="2.5" text-anchor="middle" dominant-baseline="central" fill="#ececec" font-weight="300">lpf_cv</text>
  <text x="5.73" y="104.7" font-size="3.0" text-anchor="middle" dominant-baseline="central" fill="#ececec" font-weight="300">time</text>
  <text x="15.73" y="104.7" font-size="3.0" text-anchor="middle" dominant-baseline="central" fill="#ececec" font-weight="300">fbk</text>
  <text x="25.73" y="104.7" font-size="3.0" text-anchor="middle" dominant-baseline="central" fill="#ececec" font-weight="300">mix</text>
  <text x="35.73" y="104.7" font-size="3.0" text-anchor="middle" dominant-baseline="central" fill="#ececec" font-weight="300">rMix</text>
  <text x="45.73" y="104.7" font-size="2.5" text-anchor="middle" dominant-baseline="central" fill="#ececec" font-weight="300">rSize</text>
  <text x="5.73" y="118.5" font-size="3.0" text-anchor="middle" dominant-baseline="central" fill="#ececec" font-weight="300">inL</text>
  <text x="15.73" y="118.5" font-size="3.0" text-anchor="middle" dominant-baseline="central" fill="#ececec" font-weight="300">inR</text>
  <text x="25.73" y="118.5" font-size="2.1" text-anchor="middle" dominant-baseline="central" fill="#ececec" font-weight="300">clk_out</text>
  <text x="35.73" y="118.5" font-size="3.0" text-anchor="middle" dominant-baseline="central" fill="#ececec" font-weight="300">outL</text>
  <text x="45.73" y="118.5" font-size="3.0" text-anchor="middle" dominant-baseline="central" fill="#ececec" font-weight="300">outR</text>
</svg>
```
