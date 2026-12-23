#!/usr/bin/env python3
"""gen_tables.py — build tarab_tables.h from the Magnetic.amxd device (MIT).

Magnetic drives its mechanics from two recorded sample banks:

  DelaysWowStitch2.wav     66.7 s  flutter *displacement* recordings
                                   (Lo-Fi 0..6.7 s, 201 6.7..36.7 s,
                                    Old/Dark 36.7..66.7 s)
  TapeDelayNoiseStitch.wav 210 s   tape hiss, 7 profiles x 30 s

Neither fits the 128 kB internal flash as audio, so this script:

  * FLUTTER: decimates each segment to the lowest rate that keeps its
    content (Lo-Fi is all < 50 Hz, 201/Old reach ~500 Hz), keeps a few
    seconds, crossfades the loop seam, and quantises to int8. The firmware
    plays these back exactly like the gen~ FlutterSource (slow, rate tied to
    the Repeat time).

  * NOISE: fits each 30 s profile with a model the firmware can run:
        white noise -> fitted all-pole filter (as biquads)  (hiss colour)
        + the profile's strongest hum/whine partials        (motor tones)
        x a slow random AM, where the recording has one     (dropouts)
    The firmware ticks this model on a virtual 44.1 kHz clock and reads it
    with an interpolating head at the gen~ NoiseSource speed, so the hiss
    still pitches with tape speed like the original sample playback.

Usage:
    python3 gen_tables.py /path/to/Magnetic.amxd ../tarab_tables.h
(needs numpy + scipy)
"""

import io
import os
import struct
import sys

import numpy as np
from scipy import signal
from scipy.io import wavfile

FS = 44100


# ---------------------------------------------------------------------------
# frozen .amxd container ("mx@c") -> {filename: bytes}
# ---------------------------------------------------------------------------
def unfreeze(path):
    data = open(path, "rb").read()
    base = data.find(b"mx@c")
    if base < 0:
        raise SystemExit("not a frozen Max device: no mx@c block")
    dir_off = struct.unpack(">I", data[base + 12 : base + 16])[0]
    i = base + dir_off
    files = {}
    while True:
        j = data.find(b"dire", i)
        if j < 0:
            break
        ln = struct.unpack(">I", data[j + 4 : j + 8])[0]
        chunk = data[j + 8 : j + ln]
        k, e = 0, {}
        while k < len(chunk) - 8:
            tag = chunk[k : k + 4].decode("latin1")
            l = struct.unpack(">I", chunk[k + 4 : k + 8])[0]
            val = chunk[k + 8 : k + l]
            if tag == "fnam":
                e[tag] = val.rstrip(b"\0").decode("latin1")
            elif tag in ("sz32", "of32"):
                e[tag] = struct.unpack(">I", val[:4])[0]
            k += l
        if "fnam" in e and "of32" in e:
            files[os.path.basename(e["fnam"])] = data[
                base + e["of32"] : base + e["of32"] + e["sz32"]
            ]
        i = j + ln
    return files


def load_wav(blob):
    sr, x = wavfile.read(io.BytesIO(blob))
    assert sr == FS, sr
    return x.astype(np.float64) / 32768.0


# ---------------------------------------------------------------------------
# FLUTTER
# ---------------------------------------------------------------------------
# (name, start ms, end ms, decimation factor, seconds kept)
FLUTTER_SEGS = [
    ("lofi", 0.0, 6742.108844, 160, 6.7),  # < 50 Hz content -> 275.6 Hz
    ("r201", 6742.108844, 36742.108844, 40, 7.0),  # < 500 Hz -> 1102.5 Hz
    ("old", 36742.108844, 66742.108844, 40, 7.0),
]
XFADE_S = 0.25


def build_flutter(x):
    out = []
    for name, a, b, dec, keep in FLUTTER_SEGS:
        seg = x[int(a * FS / 1000) : int(b * FS / 1000)]
        seg = seg - seg.mean()
        y = signal.resample_poly(seg, 1, dec, window=("kaiser", 8.0))
        rate = FS / dec
        n = int(keep * rate)
        xf = int(XFADE_S * rate)
        n = min(n, len(y) - xf)
        body = y[:n].copy()
        tail = y[n : n + xf]
        # loop seam: the samples that would follow the end fade into the start
        ramp = np.linspace(0.0, 1.0, xf)
        body[:xf] = body[:xf] * ramp + tail * (1.0 - ramp)
        peak = np.abs(body).max()
        q = np.clip(np.round(body / peak * 127.0), -127, 127).astype(np.int8)
        out.append((name, rate, peak, q, seg))
        print(
            "flutter %-5s rate %.1f Hz  %d samples  peak %.4f  rms %.4f"
            % (name, rate, len(q), peak, body.std())
        )
    return out


# ---------------------------------------------------------------------------
# NOISE
# ---------------------------------------------------------------------------
AR_ORDER = 10
N_TONES = 4


def levinson(r, order):
    a = np.zeros(order + 1)
    a[0] = 1.0
    e = r[0]
    for i in range(1, order + 1):
        acc = r[i] + np.dot(a[1:i], r[i - 1 : 0 : -1])
        k = -acc / e
        a_new = a.copy()
        a_new[1:i] = a[1:i] + k * a[i - 1 : 0 : -1]
        a_new[i] = k
        a = a_new
        e *= 1.0 - k * k
    return a, e


def band_levels(x):
    f, P = signal.welch(x, FS, nperseg=8192)
    db = 10 * np.log10(P + 1e-20)
    return [db[np.searchsorted(f, b)] for b in (60, 120, 250, 500, 1000, 2000, 4000, 8000, 12000)]


def build_noise(x, rng):
    profiles = []
    for i in range(7):
        seg = x[i * 30 * FS : (i + 1) * 30 * FS]
        f, P = signal.welch(seg, FS, nperseg=4096)
        df = f[1] - f[0]
        logp = np.log(P + 1e-30)
        smooth = np.exp(signal.medfilt(logp, 41))  # tones removed
        # tones: peaks well above the smoothed floor
        pr = 10 * np.log10(P / smooth)
        cand = signal.argrelmax(pr, order=3)[0]
        cand = [c for c in cand if pr[c] > 8.0 and 30 < f[c] < 16000]
        cand.sort(key=lambda c: -(P[c] - smooth[c]))
        tones = []
        for c in cand[:N_TONES]:
            lo, hi = max(c - 2, 0), c + 3
            pw = np.sum(np.maximum(P[lo:hi] - smooth[lo:hi], 0)) * df
            # refine frequency by power-weighted centroid
            w = np.maximum(P[lo:hi] - smooth[lo:hi], 0)
            fc = np.sum(f[lo:hi] * w) / max(np.sum(w), 1e-30)
            tones.append((fc, np.sqrt(2.0 * pw)))
        # all-pole fit of the smoothed (tone-free) spectrum
        full = np.concatenate([smooth, smooth[-2:0:-1]])
        r = np.real(np.fft.ifft(full))
        a, _ = levinson(r, AR_ORDER)
        ar = signal.tf2sos([1.0], a)
        # the linear-domain all-pole fit overshoots the steep low-end rolloff
        # of real hiss by 7..27 dB: add a fitted highpass (order + cutoff
        # searched against the recording's band levels)
        ref = band_levels(seg)
        target_rms = np.sqrt(np.sum(smooth) * df)
        w = rng.standard_normal(FS * 10)
        best = None
        for order in (2, 4):
            for fc in np.geomspace(25, 400, 28):
                hp = signal.butter(order, fc, "highpass", fs=FS, output="sos")
                cand_sos = np.vstack([hp, ar])
                y = signal.sosfilt(cand_sos, w)[FS:]
                y *= target_rms / y.std()
                err = np.array(band_levels(y)) - np.array(ref)
                cost = np.sum(err ** 2)
                if best is None or cost < best[0]:
                    best = (cost, cand_sos, order, fc)
        sos = best[1].copy()
        y = signal.sosfilt(sos, w)
        g = target_rms / y[FS:].std()
        sos[0, :3] *= g
        print("   highpass order %d at %.0f Hz" % (best[2], best[3]))
        # amplitude modulation (only the strongly modulated profiles)
        e = np.sqrt(np.convolve(seg * seg, np.ones(2205) / 2205, "valid"))[::441]
        cv = e.std() / e.mean()
        am = 0.0
        if cv > 0.15:
            am = min(cv * 1.6, 0.95)  # u ~ smoothed uniform: std ~0.6*am
        # verify
        ver = signal.sosfilt(sos, rng.standard_normal(FS * 20))
        t = np.arange(len(ver)) / FS
        for fc, amp in tones:
            ver += amp * np.sin(2 * np.pi * fc * t + rng.uniform(0, 6.28))
        got = band_levels(ver)
        print(
            "noise %d rms %.4f (model %.4f) cv %.2f am %.2f tones %s"
            % (i, seg.std(), ver.std(), cv, am, [(round(a_, 1), round(b_, 5)) for a_, b_ in tones])
        )
        print("   band dB err:", " ".join("%+.1f" % (g_ - r_) for g_, r_ in zip(got, ref)))
        profiles.append((sos, tones, am))
    return profiles


# ---------------------------------------------------------------------------
def fmt_arr(vals, per_line, fmt):
    lines = []
    for k in range(0, len(vals), per_line):
        lines.append("    " + ", ".join(fmt % v for v in vals[k : k + per_line]) + ",")
    return "\n".join(lines)


def main():
    if len(sys.argv) != 3:
        raise SystemExit(__doc__)
    files = unfreeze(sys.argv[1])
    fl = load_wav(files["DelaysWowStitch2.wav"])
    nz = load_wav(files["TapeDelayNoiseStitch.wav"])
    rng = np.random.default_rng(201)

    flut = build_flutter(fl)
    prof = build_noise(nz, rng)

    o = []
    o.append("/** tarab_tables.h — GENERATED by tools/gen_tables.py from Magnetic.amxd")
    o.append(" *  (MIT). Do not edit by hand; re-run the script instead.")
    o.append(" *")
    o.append(" *  kFlut*: Magnetic's recorded flutter displacement banks, decimated, looped")
    o.append(" *          (seam crossfaded) and int8-quantised. value = q/127 * peak.")
    o.append(" *  kNoise*: per-profile fit of Magnetic's 7 recorded tape-hiss banks:")
    o.append(" *          white -> biquad cascade (b0 b1 b2 a1 a2, a0 = 1) + hum partials")
    o.append(" *          (Hz, amplitude) + AM depth. Runs on a virtual 44.1 kHz clock.")
    o.append(" */")
    o.append("#pragma once")
    o.append("#include <cstdint>")
    o.append("")
    o.append("namespace tarab")
    o.append("{")
    for name, rate, peak, q, _ in flut:
        o.append("constexpr float  kFlutRate_%s = %.6ff; /* table rate, Hz */" % (name, rate))
        o.append("constexpr float  kFlutPeak_%s = %.6ff;" % (name, peak))
        o.append("constexpr int    kFlutLen_%s  = %d;" % (name, len(q)))
        o.append("static const int8_t kFlut_%s[%d] = {" % (name, len(q)))
        o.append(fmt_arr(list(q), 24, "%d"))
        o.append("};")
        o.append("")
    nsec = max(p_[0].shape[0] for p_ in prof)
    ident = np.array([[1.0, 0.0, 0.0, 1.0, 0.0, 0.0]])
    prof = [
        (np.vstack([sos] + [ident] * (nsec - sos.shape[0])), tones, am)
        for sos, tones, am in prof
    ]
    o.append("constexpr int kNoiseProfiles = 7;")
    o.append("constexpr int kNoiseSections = %d;" % nsec)
    o.append("constexpr int kNoiseTones    = %d;" % N_TONES)
    o.append("struct NoiseProfile")
    o.append("{")
    o.append("    float sos[kNoiseSections][5]; /* b0 b1 b2 a1 a2 */")
    o.append("    float tone_hz[kNoiseTones];")
    o.append("    float tone_amp[kNoiseTones];")
    o.append("    float am_depth;")
    o.append("};")
    o.append("static const NoiseProfile kNoise[kNoiseProfiles] = {")
    for sos, tones, am in prof:
        o.append("    {{")
        for s in sos:
            o.append(
                "         {%.9ef, %.9ef, %.9ef, %.9ef, %.9ef},"
                % (s[0], s[1], s[2], s[4], s[5])
            )
        o.append("     },")
        th = [t[0] for t in tones] + [0.0] * (N_TONES - len(tones))
        ta = [t[1] for t in tones] + [0.0] * (N_TONES - len(tones))
        o.append("     {" + ", ".join("%.3ff" % v for v in th) + "},")
        o.append("     {" + ", ".join("%.6ef" % v for v in ta) + "},")
        o.append("     %.4ff}," % am)
    o.append("};")
    o.append("} // namespace tarab")
    open(sys.argv[2], "w").write("\n".join(o) + "\n")
    print("wrote", sys.argv[2])


if __name__ == "__main__":
    main()
