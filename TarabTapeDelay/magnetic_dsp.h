/** magnetic_dsp.h — the gen~ function library of Magnetic, in C++
 *
 *  Every function here is a direct port of a GenExpr function from the
 *  Magnetic.amxd codeboxes (Tape / PreAmps / NoiseSource /
 *  outputStageAndSaturation). Names follow the gen~ originals so the two can
 *  be read side by side. Header-only and free of libDaisy/DaisySP so the
 *  engine also compiles on the host for offline tests (tools/host_render.cpp).
 *
 *  Filters whose gen~ versions recompute coefficients every sample from a
 *  per-sample-smoothed cutoff are split here into SetFreq() (call per block)
 *  and Process() (per sample) — same response, a fraction of the trig.
 */
#pragma once

#include <cmath>
#include <cstdint>

namespace tarab
{
constexpr float kPi    = 3.14159265358979f;
constexpr float kTwoPi = 6.28318530717959f;

inline float clampf(float x, float lo, float hi)
{
    return x < lo ? lo : (x > hi ? hi : x);
}
inline float mixf(float a, float b, float t) { return a + (b - a) * t; }
inline float dbtoa(float db) { return powf(10.f, db * 0.05f); }
inline float wrap01(float x) { return x - floorf(x); }

/** sin(2*pi*p) for p in turns, any range. Parabola + one correction step,
 *  ~0.1 % error — for LFOs, windows and quiet hum partials, where newlib's
 *  sinf (100-200 cycles on the M7) would cost several % CPU per call site */
inline float SinTurn(float p)
{
    float t = p - floorf(p) - 0.5f; /* -0.5..0.5, sin(2pi p) = -sin(2pi t) */
    float y = 8.f * t - 16.f * t * fabsf(t);
    y       = 0.225f * (y * fabsf(y) - y) + y;
    return -y;
}

// ---------------------------------------------------------------------------
// non-linearities (gen: Tape / PreAmps / outputStage)
// ---------------------------------------------------------------------------
/** tanh Lambert approximation — Magnetic's main tape curve */
inline float tnhLam(float x)
{
    float x2 = x * x;
    float a  = (((x2 + 378.f) * x2 + 17325.f) * x2 + 135135.f) * x;
    float b  = ((28.f * x2 + 3150.f) * x2 + 62370.f) * x2 + 135135.f;
    return clampf(a / b, -1.f, 1.f);
}
/** polynomial saturation ('Old' loop, 'Old'/'Dark' final stage) */
inline float polysat(float x)
{
    if(x > 1.875f)
        return 0.999995f;
    if(x < -1.875f)
        return -0.999995f;
    float x2 = x * x, x3 = x * x2;
    return (x + x3 * -0.18963f + x3 * x2 * 0.016182f) * 0.999995f;
}
/** cubic non-linearity, quasi josIII ('Lo-Fi' loop) */
inline float cnl(float x)
{
    x = clampf(x, -1.f, 1.f);
    return x * (1.f - 0.333333f * x * x);
}
/** parabolic saturation ('Dark' loop), gen parsat(x, 1, 1) */
inline float parsat(float x)
{
    float x1 = clampf(x, -1.f, 1.f);
    return x1 * (1.f - fabsf(x1) * 0.25f);
}
/** passive saturation (inside the 'Dark' trap filters) */
inline float simpSat(float x)
{
    x = clampf(x, -1.f, 1.f);
    return 0.5f * x * (3.f - x * x);
}
/** static limit: passes at 1, limits toward 4 */
inline float softStatic(float x)
{
    if(x > 1.f)
        return (1.f - 4.f / (x + 3.f)) * 4.f + 1.f;
    if(x < -1.f)
        return (1.f + 4.f / (x - 3.f)) * -4.f - 1.f;
    return x;
}
/** PreAmps: 'bright' tanh (dry input stage). gen builds it from an exp
 *  approximation into a lookup table; tnhLam is the same curve, cheaper
 *  than newlib tanhf */
inline float tnhA(float x) { return tnhLam(x); }
/** PreAmps: 'dark and dirty' tanh (wet input stage) */
inline float tnhC(float x)
{
    float xx = clampf(x, -3.f, 3.f);
    return xx * ((27.f + xx * xx) / (27.f + 9.f * xx * xx));
}

// ---------------------------------------------------------------------------
// smoothers
// ---------------------------------------------------------------------------
/** gen rsmooth: s = seconds to drop 6 dB */
struct RSmooth
{
    float z = 0.f;
    float Process(float x, float s, float sr)
    {
        z += (x - z) * (0.693147f / (s * sr));
        return z;
    }
};

/** gen dcblock(): y = x - x1 + 0.9997 y1 */
struct DcBlock
{
    float x1 = 0.f, y1 = 0.f;
    float Process(float x)
    {
        float y = x - x1 + 0.9997f * y1;
        x1      = x;
        y1      = y;
        return y;
    }
};

// ---------------------------------------------------------------------------
// filters
// ---------------------------------------------------------------------------
/** gen eAllPoleLPHP6: 6 dB one-pole; HP output is the INTENTIONALLY wrong
 *  'lp - x' (Tape) or the right 'x - lp' (PreAmps) — pick per call site */
struct AllPole6
{
    float y0 = 0.f, f = 0.5f;
    void  SetFreq(float hz, float sr)
    {
        f = clampf(sinf(hz * kTwoPi / sr), 0.00001f, 0.99999f);
    }
    float Lp(float x)
    {
        y0 = mixf(y0, x, f);
        return y0;
    }
    float HpWrong(float x) { return Lp(x) - x; }
    float Hp(float x) { return x - Lp(x); }
};

/** gen ePoleZeroLPHP / cPoleZeroLPHP: 6 dB pole/zero */
struct PoleZero6
{
    float R = 0.f, a0 = 0.1f, a1 = 0.8f;
    void  SetFreq(float hz, float sr)
    {
        float fc = kPi * clampf(hz, 1.f, sr * 0.5f) / sr;
        a0       = fminf(2.f * sinf(fc) / (cosf(fc) + sinf(fc)), 0.999999f);
        a1       = 1.f - a0 * 2.f;
    }
    float Lp(float x)
    {
        float w  = x * a0;
        float lp = R + w;
        R        = w + lp * a1;
        return lp;
    }
    float Hp(float x) { return x - Lp(x); }
};

/** gen SallenAndKey: 12 dB trapezoidal SVF-style, 'res' = 0..~1 */
struct SallenKey
{
    float ic1 = 0.f, ic2 = 0.f;
    float k = 0.f, a1 = 0.f, a2 = 0.f, a3 = 0.f, a4 = 0.f, a5 = 0.f;
    void  Set(float hz, float res, float sr)
    {
        float x  = kPi * (hz / sr);
        float x2 = x * x, x3 = x2 * x, x5 = x2 * x3;
        float g  = x5 * 0.133333f + x3 * 0.333333f + x; /* gen tnA() */
        k        = 2.f * res;
        float gp = 1.f + g;
        float a0 = 1.f / (gp * gp - g * k);
        a1       = k * a0;
        a2       = gp * a0;
        a3       = g * a2;
        a4       = 1.f / gp;
        a5       = g * a4;
    }
    /** type 0 = lowpass, 1 = 'highpass hack' */
    float Process(float v0, int type)
    {
        float v1 = a1 * ic2 + a2 * ic1 + a3 * v0;
        float v2 = a4 * ic2 + a5 * v1;
        ic1      = 2.f * (v1 - k * v2) - ic1;
        ic2      = 2.f * v2 - ic2;
        return type == 1 ? v0 - v2 : v2;
    }
};

/** gen LoresHipass / mpLores: MSP [lores~]-style resonant 2-pole.
 *  Lp() = lores, HpFlip() = 'x - lores' dirty highpass ('Lo-Fi' trap) */
struct Lores
{
    float ya = 0.f, yb = 0.f, scl = 0.f, r2 = 0.f;
    void  Set(float hz, float q, float sr)
    {
        float frad = cosf(hz * kTwoPi / sr);
        float res  = 0.882497f * expf(q * 0.125f);
        scl        = frad * res * -2.f;
        r2         = res * res;
    }
    float Lp(float x)
    {
        float o = x * (scl + r2 + 1.f) - (scl * ya + r2 * yb);
        yb      = ya;
        ya      = o;
        return o;
    }
    float HpFlip(float x) { return x - Lp(x); }
};

/** direct form 1 biquad, MSP coefficient naming (a = ff, b = fb) */
struct BiquadDf1
{
    float a0 = 1.f, a1 = 0.f, a2 = 0.f, b1 = 0.f, b2 = 0.f;
    float x1 = 0.f, x2 = 0.f, y1 = 0.f, y2 = 0.f;
    float Process(float x)
    {
        float y = a0 * x + a1 * x1 + a2 * x2 - b1 * y1 - b2 * y2;
        x2      = x1;
        x1      = x;
        y2      = y1;
        y1      = y;
        return y;
    }
    /** RBJ shelves exactly as Magnetic's bqShelfCoeffs.js */
    void SetLowShelf(float f0, float db, float sr) { SetShelf(f0, db, 1.4f, sr, false); }
    void SetHighShelf(float f0, float db, float sr) { SetShelf(f0, db, 0.42f, sr, true); }

  private:
    void SetShelf(float f0, float db, float Q, float sr, bool high)
    {
        f0          = clampf(f0, 5.f, sr * 0.5f);
        float A     = powf(10.f, db / 40.f);
        float w0    = kTwoPi * f0 / sr;
        float cw    = cosf(w0);
        float alpha = sinf(w0) / (2.f * Q);
        float sA    = 2.f * sqrtf(A) * alpha;
        float B0, B1, B2, A0, A1, A2;
        if(!high)
        {
            B0 = A * ((A + 1.f) - (A - 1.f) * cw + sA);
            B1 = 2.f * A * ((A - 1.f) - (A + 1.f) * cw);
            B2 = A * ((A + 1.f) - (A - 1.f) * cw - sA);
            A0 = (A + 1.f) + (A - 1.f) * cw + sA;
            A1 = -2.f * ((A - 1.f) + (A + 1.f) * cw);
            A2 = (A + 1.f) + (A - 1.f) * cw - sA;
        }
        else
        {
            B0 = A * ((A + 1.f) + (A - 1.f) * cw + sA);
            B1 = -2.f * A * ((A - 1.f) + (A + 1.f) * cw);
            B2 = A * ((A + 1.f) + (A - 1.f) * cw - sA);
            A0 = (A + 1.f) - (A - 1.f) * cw + sA;
            A1 = 2.f * ((A - 1.f) - (A + 1.f) * cw);
            A2 = (A + 1.f) - (A - 1.f) * cw - sA;
        }
        a0 = B0 / A0;
        a1 = B1 / A0;
        a2 = B2 / A0;
        b1 = A1 / A0;
        b2 = A2 / A0;
    }
};

/** 2-pole state-variable filter (Zavalishin TPT form), LP and HP outputs.
 *  Not part of Magnetic: it drives the panel's DJ filter. Coefficients are
 *  set per block; the state stays continuous when they change. */
struct Svf2
{
    float a1 = 1.f, a2 = 0.f, a3 = 0.f, k = 1.414214f, ic1 = 0.f, ic2 = 0.f;
    void  Set(float hz, float q, float sr)
    {
        float g = tanf(kPi * clampf(hz, 10.f, sr * 0.49f) / sr);
        k       = 1.f / q;
        a1      = 1.f / (1.f + g * (g + k));
        a2      = g * a1;
        a3      = g * a2;
    }
    void Process(float v0, float& lp, float& hp)
    {
        float v3 = v0 - ic2;
        float v1 = a1 * ic1 + a2 * v3;
        float v2 = ic2 + a2 * ic1 + a3 * v3;
        ic1      = 2.f * v1 - ic1;
        ic2      = 2.f * v2 - ic2;
        lp       = v2;
        hp       = v0 - k * v1 - v2;
    }
};

/** gen mtof as used by bqShelfCoeffs.js */
inline float mtof(float m) { return 440.f * expf(0.057762265f * (m - 69.f)); }

/** cheap white noise, -1..1 */
struct Lcg
{
    uint32_t s = 0x2F6E2B1u;
    float    Next()
    {
        s = s * 1664525u + 1013904223u;
        return (float)(int32_t)s * 4.6566129e-10f;
    }
};

/** 4-point, 3rd-order Hermite interpolation (gen interp="cubic") */
inline float Hermite(float xm1, float x0, float x1, float x2, float t)
{
    float c0 = x0;
    float c1 = 0.5f * (x1 - xm1);
    float c2 = xm1 - 2.5f * x0 + 2.f * x1 - 0.5f * x2;
    float c3 = 0.5f * (x2 - xm1) + 1.5f * (x0 - x1);
    return ((c3 * t + c2) * t + c1) * t + c0;
}

} // namespace tarab
