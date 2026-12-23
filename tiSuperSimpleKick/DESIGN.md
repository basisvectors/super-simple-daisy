# Super Simple Kick — design notes

A Battering-Ram-class kick drum for the supersimple daisy (tissd PCB, general
panel print). Written 2026-11-16 from the Shakmat Battering Ram user manual
(https://shakmat.com/doc/ram/RAM-User_Manual.pdf, rev. 2026-04) plus what we
learned building the PERC mode of Super Simple Osc.

Goal, in the user's words: *fat techno kicks with a decent amount of control,
really fast, as good as the Battering Ram.*

---

## 1. What the Battering Ram actually is

Everything in this section is from the manual unless marked *(inference)*.

**Format.** 8 HP, 21 mm deep, 85 mA / 10 mA. "Based on an original design by
Marc Nostromo." Audio out ±5 V. Pitch and Velocity inputs 0..+5 V, all other
CV inputs −5..+5 V.

**Five sound knobs, each described once:**

| knob | manual wording | what it is in synth terms |
|---|---|---|
| **Pitch** | "two octaves from C1 to C3, with C2 in the middle", V/oct jack 0–5 V, menu option for 5 octaves C0–C5 | base frequency 32.7–130.8 Hz, centre 65.4 Hz |
| **Decay** | "affect the length of the decay", has CV | amplitude envelope decay time |
| **Click** | "controls the amount of envelope applied to the pitch, adding a clicky transient", has CV | **pitch-envelope amount** |
| **Depth** | "regulates the decay of the pitch envelope... At its minimum value, the envelope becomes very clicky, while increasing it makes the envelopes resemble a typical 909 kick drum" | **pitch-envelope decay time** |
| **Drive** | two types, amount knob + CV | waveshaper amount |

The thing to notice: **the Battering Ram has no noise generator and no
separate click circuit.** "Click" is the pitch sweep itself. With DEPTH at
minimum the sweep is over in a couple of milliseconds, and a sine that drops
several octaves in 2 ms *is* a click. With DEPTH up the same sweep becomes the
909-style "pew" pitch bend. Two knobs, one envelope, no crossfading between
sources — that is why every combination sounds like a kick.

**Drive.** Two modes selected by a button:

- green: "a complex two-stage wavefolder that adds harmonics and compression
  to the sound without excessive distortion"
- red: "closer to clipping distortion and introduces a higher amount of
  harmonics"

The product blurb calls it "smooth drive/compression to hard-clipping
distortion for core music lovers."

**Velocity & level.** Unipolar 0–5 V, sampled "at the time of the trigger".
No cable = constant level, set by holding the Level button and turning the
Drive pot. Cable inserted = the same gesture sets the *minimum* level (what
plays at 0 V); 5 V = maximum. Three LEDs show the level.

**Trigger.** Rising edge, gate length ignored. **Gate mode** button adds a
hold stage to the envelopes, "transforms the Battering Ram into a versatile
and powerful bassline module" together with V/oct.

**HPF.** "3rd-order 30 Hz low-cut filter designed to remove infrasub-
frequencies, which can otherwise occupy a substantial portion of the signal's
headroom." Button on/off.

**Envelope out.** The amplitude envelope, 0–5 V (menu: 0–8 V), invertible
"for ducking effects".

**Pitch lock.** Freezes the tuning; the pitch pot becomes a ±1 octave switch.

**Store/recall.** Long press stores a panel snapshot, short press recalls it.
Recalled parameters stay locked until the pot is "turned past its previous
position" (soft takeover, button blinks until caught). 16 presets over Select
Bus.

*(inference)* Store/recall, soft takeover, Select Bus presets, a menu system
and "controls thoughtfully mapped to provide sweet spots at every combination"
all say the sound engine is digital (MCU + DAC, analog output stage). Nothing
in it depends on analog circuitry, so all of it is reachable in float DSP on
the Daisy. The real craft in the module is the **mapping curves**, which the
manual does not give; those we tune by ear on hardware.

---

## 2. Where it should live: a standalone firmware

Build **`tissd/tiSuperSimpleKick/`** (TARGET `SuperSimpleKick`), not a
fourth mode of Super Simple Osc.

- **Speed.** The ask is "nice kicks really fast". A standalone build puts all
  five Battering Ram knobs on the base layer with nothing to hold or cycle.
- **Flash.** Super Simple Osc is at 128,932 B = 98.4 % of internal flash. A
  fourth mode means the bootloader build. A hand-written float engine costs
  ~10 kB over the 79 kB libDaisy baseline (TissdDelay yardstick), so the
  standalone build lands around 90 kB and flashes with plain `make
  program-dfu`.
- **Jacks.** The Battering Ram's six jacks (trigger, pitch, velocity, decay,
  click, drive) map 1:1 onto gIn1 plus five of the six CV jacks, with one
  jack to spare.
- **Reusable anyway.** Write the engine as a `ti::Voice` (copy `ti_voice.h`
  and `ti_params.h` from `ticomplexosc/`). Later it can replace or join PERC
  in the osc under `BOOT_SRAM` with no engine changes.

The existing PERC mode is a different instrument (phase-modulation kick with
18 parameters, hats at the other end). Keep it; this is the "one knob per job"
kick.

---

## 3. Panel map (general print)

Knobs are printed 1–6, each CV jack carries its knob's number, gates are
gIn1 / gIn2 / gOut. Every jack sums into its knob except jack 2.

### Base layer — the Battering Ram's panel

| knob | name | range | jack |
|---|---|---|---|
| 1 (top) | **DECAY** | time to silence (−60 dB) 60 ms .. 5 s, exponential | 1 = decay CV |
| 2 | **PITCH** | C1..C3 (2 oct), C2 centre; layer-2 option 5 oct | **2 = V/OCT**, not summed (±5 V = ±60 st, 0 V = knob) |
| 3 | **DEPTH** | pitch-env decay 1.5 ms .. 250 ms, exponential | 3 = depth CV (the Ram has none; free bonus) |
| 4 | **CLICK** | pitch-env amount 0 .. ~5 oct, squared taper | 4 = click CV |
| 5 | **DRIVE** | 0..1, squared taper | 5 = drive CV |
| 6 | **LEVEL** | output level / velocity floor | **6 = VELOCITY**, 0–5 V, sampled at the trigger |

LEVEL + jack 6 reproduces the Ram's velocity logic without cable sensing: with
nothing patched the knob is the level; with a CV patched the knob is the level
at 0 V and the CV adds on top (clamped at 1).

| gate | function |
|---|---|
| gIn1 | trigger (rising edge), or gate when gate mode is on |
| gIn2 | **accent**: a high level at trigger time pushes velocity to max and adds ACCENT amount of drive |
| gOut | **duck gate**: high while the amp envelope is above about −30 dB. Patch to a VCA/slew for the Ram's "inverted envelope" sidechain. The panel has no CV out and the Patch SM audio outs are AC-coupled, so a true envelope CV is not available. |

Buttons and LEDs:

| | tap | hold |
|---|---|---|
| LEFT | manual trigger | layer 1 (shape) |
| RIGHT | drive type: FOLD ↔ CLIP | layer 2 (setup) |

Right LED = drive type (off = fold, on = clip). Left LED = trigger flash;
blinks while a layer is held (same convention as Super Simple Osc).

### Layer 1 — hold LEFT: "shape" (sound, beyond the Ram)

| knob | name | range | default |
|---|---|---|---|
| 1 | **PUNCH** | amp-env attack 0.2 ms .. 15 ms and curve (snappy → round) | 0.15 |
| 2 | **FINE** | ±1 semitone | 0.5 |
| 3 | **SWEEP CURVE** | pitch-env shape: exponential (Ram) → near-linear (808-ish) | 0 |
| 4 | **TRANSIENT** | filtered noise burst, 2–6 ms, for an extra beater click | 0 |
| 5 | **DRIVE BLEND** | continuous morph fold ↔ clip (the tap jumps to either end) | per type |
| 6 | **TONE** | post-drive lowpass 20 kHz → 300 Hz | 0.85 (~8 kHz) |

### Layer 2 — hold RIGHT: "setup" (the Ram's buttons and menu)

| knob | name | range |
|---|---|---|
| 1 | **GATE MODE** | below half = trigger, above half = gate with hold |
| 2 | **PITCH RANGE** | 2 oct (C1–C3) / 5 oct (C0–C5) |
| 3 | **HPF** | off → 3rd-order low-cut 20..120 Hz (Ram = 30 Hz) |
| 4 | **ACCENT** | how much gIn2 adds (level + drive) |
| 5 | **VEL → DRIVE** | how much velocity also feeds the drive stage (0 = output level only, like the Ram) |
| 6 | **OUT TRIM** | −12..0 dB, for matching other modules |

Store/recall and pitch lock are phase 2 (see §6). Both layers use the
catch-on-move `ParamBank` from the osc, which already does the Ram's "turn
the pot past its previous position" behaviour.

---

## 4. Signal path

```
trigger ──► phase reset, env restart, sample velocity
            │
pitch env   p(t) = exp(-t / DEPTH)   (SWEEP CURVE bends toward linear)
            freq = f0 · 2^(CLICK_oct · p(t)), peak clamped at 6 kHz
            │
sine osc  ──► amp env  a(t): PUNCH attack, exp decay DECAY, hold if gate mode
            │
            ▼
         × velocity (VEL→DRIVE share goes here, the rest after the drive)
            │
         DRIVE  fold or clip, blended, gain-compensated   ◄── applied AFTER the
            │                                                 envelope: see note
         TONE lowpass ─► HPF 3rd-order ─► DC block ─► × level ─► safety clip
            │
         OUT L = OUT R
gOut = a(t) > -30 dB
```

### Pitch envelope — the Ram's two-knob trick

- `p(t)` is a one-pole exponential decay with time constant DEPTH. Update it
  per sample (`p *= coef`), it is one multiply.
- CLICK maps to octaves with a squared taper so the bottom half of the knob
  covers 0..1.25 oct (tonal 909/techno sweeps) and the top half runs out to
  ~5 oct (clicks).
- Clamp the instantaneous frequency at ~6 kHz so a high-tuned kick with CLICK
  and a tiny DEPTH never sweeps toward Nyquist and whistles.
- At DEPTH minimum (1.5 ms) with CLICK high the sine falls from a few kHz to
  the fundamental inside two cycles; that transient is the Ram's click. Do
  not add noise to get it; noise is the optional TRANSIENT on layer 1.
- SWEEP CURVE: blend `p` with `p^0.5` (slower initial drop) to approximate a
  linear-ish 808-style bend. Keep 0 = pure exponential, which is the Ram.

### Oscillator

Plain sine with a phase accumulator (`sinf`, or DaisySP `Oscillator`).
**Reset phase to 0 on every trigger** so every hit has an identical waveform
start; a random or continuing phase makes a kick sound inconsistent under
drive. Try a fixed start phase of ~π/4 as an experiment: it gives a slightly
harder attack without any noise.

### Amplitude envelope

- Attack: PUNCH sets 0.2–15 ms. The Ram's is clearly short; 0.5 ms default.
  Never 0: an instant start on a sine at phase 0 is fine, but at a non-zero
  phase it thumps the DC blocker.
- Decay: exponential, calibrated as time to −60 dB, 60 ms .. 5 s (the Ram goes
  to "long sub-bass drums"). A 1/e time reads wrong: a "350 ms" kick that still
  rings at half a second is not a 350 ms kick.
  Exponential is what makes short settings punchy and long ones boomy without
  a shape control.
- Gate mode: hold at 1.0 while gIn1 is high, then decay.
- Retrigger while ringing: if `a(t) > 0.05` when a trigger lands, run a
  1 ms linear fade to zero, *then* reset phase and restart. This is the
  difference between a clean 16th-note roll and one that clicks randomly.

### Drive — after the envelope, which is what "compression" means here

Putting the waveshaper after the amplitude envelope is the whole reason the
Ram's green mode reads as "drive/compression": the loud start of the hit is
flattened, the quiet tail passes clean, so the tail is relatively louder and
the kick sounds longer, denser and more "glued". A waveshaper before the
envelope would just be a static timbre.

**FOLD (green).** Two stages. *Revised 2026-11-27 after the first hardware
listening, where the kick got buried in the mix; the original single static
shaper is described at the end of this item.*

1. An asymmetric sine folder on the **unit** sine `s`, before the envelope,
   used **in parallel**:

   ```
   a = π/2 · g,   g = 1 + 5 · drive · sqrt(env)      fold depth
   b = 0.45 · drive                                    asymmetry
   h = sin(a(s + b)) − sin(ab)·J0(a) − 2·J1(a)·cos(ab)·s
   y = s + 2 · drive · h
   ```

   `h` is the folder with its exact DC and fundamental removed (Jacobi-Anger
   expansion of `sin(a sin t)` and `cos(a sin t)`; J0 and J1 are a table
   built at Init). The clean sine always supplies the fundamental, so DRIVE
   only adds harmonics and can never take the weight away. A plain folder's
   own fundamental is `2·J1(a)·cos(ab)`, which passes through zero as the
   fold deepens: measured, a plain folder had harmonics up to 50 dB *over*
   the fundamental at some settings. The bias `b` makes even harmonics; the
   2nd (the octave, ~100 Hz) is what reads on small speakers and through a
   bassline. Fold depth follows `sqrt(env)`, so the harmonics fade more
   slowly than the volume and the body of the hit keeps them. During the
   click sweep, `a` is capped at `20 kHz / f` so folded harmonics of a
   several-kHz sine cannot alias.
2. ×envelope, then the `tanh` limiter with makeup `1 / tanh(lim)`: the
   "compression", unchanged.

   Measured at 49 Hz, harmonic level re the fundamental, attack / body:

   | DRIVE | octave (H2) | H3 | energy above the fundamental |
   |---|---|---|---|
   | 10 o'clock, old | −33 / −60 dB | −13 / −26 dB | 5 % / 0 % |
   | 10 o'clock, new | −13 / −13 dB | −10 / −11 dB | 14 % / 11 % |
   | 1 o'clock, new | −12 / −1 dB | −16 / −6 dB | 25 % / 53 % |
   | full, new | −18 / −2 dB | −10 / −4 dB | 50 % / 72 % |

   *Original version:* `y = sin(k·x)` on the post-envelope signal with
   `k = π/2 · (1 + 1.5·drive²)`. Folding stopped as soon as the envelope fell
   below the fold threshold, within ~40 ms, so the body was a bare sine.

**CLIP (red).** Pre-gain 1..~30 (exponential), then a hard clip at ±1 with a
small cubic knee (no knee aliases harder and gains nothing). Post gain
compensates.

**BLEND** crossfades the two outputs. Each type is also crossfaded against
the dry signal by the DRIVE knob so drive 0 is exactly clean.

**Aliasing.** A hard clip on a 50 Hz sine is harmless at 48 kHz, but the
click phase pushes the sine to kilohertz and the clipped harmonics of that
alias audibly. Cheapest fix for a single-voice firmware: **run the codec at
96 kHz** (`panel.hw.SetAudioSampleRate(SAI_96KHZ)` before `StartAudio`,
block size 16). The whole voice is a few hundred flops per sample; 96 kHz
costs nothing. If that ever proves awkward, 2× oversample only the drive
stage with a half-band pair.

### Output filtering

- TONE: one-pole lowpass, 20 kHz down to 300 Hz. Tames clip fizz; the Ram
  has nothing here and arguably wants it.
- HPF: 3rd-order Butterworth low-cut (one-pole cascaded with a biquad),
  default off, Ram = 30 Hz. Note the Ram's reason: infrasonics eat
  headroom. On a digital engine this matters *before the safety clip*, so
  place it ahead of the final limiter.
- DC blocker: a one-pole at 5 Hz, written in the voice. **Not**
  `daisysp::DcBlock`: that has a fixed 0.99 pole whatever the sample rate,
  which at 96 kHz is a ~150 Hz high-pass (−10 dB at 49 Hz). The first build
  shipped with it and was the main reason the kick sounded buried.
- Safety: untouched below 0.75, then a `tanh` shoulder towards ±1. With
  the full fundamental back, the 30 Hz HPF's overshoot on a squared-off,
  heavily driven attack reaches 1.3–1.5, and a hard clamp there clicks.

### Velocity

Sampled at the trigger, never continuously, so CV moving mid-ring cannot
warble the tail (lesson from PERC). The Ram applies it to output level only.
VEL→DRIVE lets part of it feed the drive instead, which is how an analog kick
responds to hitting harder and sounds far more musical on rolls. Default
0.5.

---

## 5. Defaults: a techno kick on power-up

| | value | note |
|---|---|---|
| PITCH | knob at 0.33 → ~48 Hz (G1) | the Ram's centre of 65 Hz is high for techno |
| DECAY | 600 ms to silence | |
| DEPTH | 25 ms | |
| CLICK | 0.45 → ~1 octave | tonal punch, not yet a click |
| DRIVE | 0.4, FOLD | |
| LEVEL | 0.8 | |
| PUNCH | 0.5 ms attack, snappy | |
| TONE | ~8 kHz | |
| HPF | off | |

Second reference setting to tune against, "rumble": DECAY 1.2 s, DEPTH
60 ms, CLICK 0.3, CLIP 0.6, HPF 30 Hz, TONE 2 kHz.

Tapers to tune by ear on hardware: these four are the "sweet spots at every
combination" and the manual does not give them.

- CLICK squared (0..5 oct), DEPTH exponential (1.5..250 ms)
- DECAY exponential (60 ms..5 s to silence), DRIVE squared for fold, cubed for clip

---

## 6. Phases

**Phase 1 — the engine, flashable.** `SuperSimpleKick.cpp` (panel, layers,
LEDs, gates; a trimmed copy of the osc chassis with one voice) +
`kick_voice.cpp` (the `ti::Voice`). Copy `ti_voice.h`, `ti_params.h`
unchanged. README with the panel tables above. Estimated 90 kB, `BOOT_NONE`.

**Phase 2 — the Ram's conveniences.**

- Store/recall: LEFT held + tap RIGHT = store, RIGHT held + tap LEFT =
  recall (the combo convention from Super Simple Texture). Persist with
  libDaisy `PersistentStorage` in QSPI. The soft-takeover is already there.
- Pitch lock: a layer-2 toggle that freezes `f0` and turns PITCH into a
  three-position octave switch.
- Level LEDs: the left LED's brightness (PWM) as a velocity meter.

**Phase 3 — back into Super Simple Osc** as PERC's replacement or a fourth
mode, under `BOOT_SRAM`. No engine changes; only the mode table and the
V/OCT channel (the osc uses the TIME/knob 2 jack for V/OCT in every mode,
which is the same jack this design uses).

---

## 7. What this gives over the Ram, and what it cannot

Extra: a CV jack on DEPTH, continuous fold↔clip blend, TONE, TRANSIENT,
accent gate, sweep curve, adjustable HPF, velocity into drive, 96 kHz.

Missing: the envelope CV output (no CV out on the panel; gOut duck gate is
the substitute), 16 Select-Bus presets (one stored snapshot in phase 2), and
an analog output stage. Whether the Ram's drive has an analog component is
not stated anywhere; if it does, the fold/limiter pair above is the digital
model of the same idea.
