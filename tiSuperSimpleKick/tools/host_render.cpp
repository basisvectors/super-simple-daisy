/* host_render.cpp — render Super Simple Kick on a desktop and measure it.
 *
 * Build (from tiSuperSimpleKick/):
 *   c++ -std=c++17 -O1 -Itools -I. tools/host_render.cpp kick_voice.cpp -o /tmp/kick
 *
 * Usage:  /tmp/kick [out.wav] [knob overrides...]
 *   overrides:  N=v    base knob N (1..6, panel numbering) = v (0..1)
 *               aN=v   hold-LEFT layer knob N
 *               bN=v   hold-RIGHT layer knob N
 *   e.g.  /tmp/kick k.wav 5=0.8        DRIVE at 0.8, fold
 *         /tmp/kick k.wav 5=0.8 a5=1   DRIVE at 0.8, clip
 *
 * Renders 5 hits at 96 kHz (0, 0.5 s, a retrigger at 0.75 s while ringing,
 * 1.0 s and a fast roll at 1.0625 s) and prints, for the FIRST hit:
 *   - peak, NaN count, how long it stays above -30 dB
 *   - RMS per window (how much the drive lifts the body / tail)
 *   - harmonics 1..8 of the settled pitch in the body window, dB re H1
 *     (Hann-windowed Goertzel), and the share of body energy above H1:
 *     the "can you hear it on small speakers / in a busy mix" number
 *   - the largest sample-to-sample jump around the retrigger
 */
#include "ti_voice.h"
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <vector>

using namespace ti;

static void WriteWav(const char* path, const std::vector<float>& s, int sr)
{
    FILE* f = fopen(path, "wb");
    if(!f)
        return;
    uint32_t n = s.size(), ds = n * 2, u;
    uint16_t h;
    fwrite("RIFF", 1, 4, f);
    u = 36 + ds;
    fwrite(&u, 4, 1, f);
    fwrite("WAVEfmt ", 1, 8, f);
    u = 16;
    fwrite(&u, 4, 1, f);
    h = 1;
    fwrite(&h, 2, 1, f);
    fwrite(&h, 2, 1, f);
    u = sr;
    fwrite(&u, 4, 1, f);
    u = sr * 2;
    fwrite(&u, 4, 1, f);
    h = 2;
    fwrite(&h, 2, 1, f);
    h = 16;
    fwrite(&h, 2, 1, f);
    fwrite("data", 1, 4, f);
    fwrite(&ds, 4, 1, f);
    for(float v : s)
    {
        int16_t q = (int16_t)lrintf(fmaxf(-1.f, fminf(1.f, v)) * 32767.f);
        fwrite(&q, 2, 1, f);
    }
    fclose(f);
}

/* Hann-windowed Goertzel magnitude at frequency f over [a, b) */
static double Mag(const std::vector<float>& s, int a, int b, double f, double sr)
{
    double w = 2.0 * M_PI * f / sr, c = 2.0 * cos(w), s1 = 0, s2 = 0;
    int    n = b - a;
    for(int i = 0; i < n; i++)
    {
        double win = 0.5 - 0.5 * cos(2.0 * M_PI * i / (n - 1));
        double s0  = s[a + i] * win + c * s1 - s2;
        s2         = s1;
        s1         = s0;
    }
    return sqrt(s1 * s1 + s2 * s2 - c * s1 * s2) / n;
}

static double Rms(const std::vector<float>& s, int a, int b)
{
    double acc = 0;
    for(int i = a; i < b; i++)
        acc += s[i] * s[i];
    return sqrt(acc / (b - a));
}

int main(int argc, char** argv)
{
    const float sr = 96000.f;
    alignas(8) static unsigned char mem[kKickVoiceBytes];
    Voice* v = CreateKickVoice(mem, sizeof mem);
    if(!v)
    {
        printf("arena too small\n");
        return 1;
    }
    v->Init(sr);

    Ctl c;
    memset(&c, 0, sizeof c);
    c.sr = sr;
    v->Defaults(LAYER_BASE, c.p);
    v->Defaults(LAYER_SHIFT, c.alt);
    v->Defaults(LAYER_SHIFT2, c.alt2);
    c.note = 36.f; /* 0 V on the V/OCT jack */

    const char* wav = "kick.wav";
    for(int i = 1; i < argc; i++)
    {
        const char* s  = argv[i];
        const char* eq = strchr(s, '=');
        if(!eq)
        {
            wav = s;
            continue;
        }
        float* layer = c.p;
        if(s[0] == 'a')
            layer = c.alt, s++;
        else if(s[0] == 'b')
            layer = c.alt2, s++;
        int k = atoi(s) - 1; /* panel numbering 1..6 -> 0..5 */
        if(k >= 0 && k < kNumKnobs)
            layer[k] = atof(eq + 1);
    }

    const int   block = 32;
    const int   total = (int)(sr * 2.f);
    const int   hits[] = {0, (int)(sr * 0.5f), (int)(sr * 0.75f), (int)(sr * 1.f),
                          (int)(sr * 1.0625f)};
    const int   nh = 5;
    int         hi = 0;
    std::vector<float> out;
    out.reserve(total);
    for(int n = 0; n < total; n += block)
    {
        bool on = hi < nh && n >= hits[hi];
        if(on)
            hi++;
        c.gate_on = c.gate = on;
        v->SetControls(c);
        for(int i = 0; i < block; i++)
        {
            float l, r;
            v->Process(l, r);
            out.push_back(l);
        }
    }
    WriteWav(wav, out, (int)sr);

    float peak = 0;
    int   nan  = 0;
    for(float x : out)
    {
        if(x != x)
            nan++;
        peak = fmaxf(peak, fabsf(x));
    }
    int last = 0;
    for(int i = 0; i < hits[1]; i++)
        if(fabsf(out[i]) > 0.0316f)
            last = i;
    printf("peak %.3f  nan %d  above -30 dB for %.0f ms\n", peak, nan,
           last * 1000.f / sr);

    const float tw[] = {0.f, 0.02f, 0.06f, 0.1f, 0.18f, 0.3f, 0.45f};
    printf("rms dBFS  ");
    for(int i = 0; i < 6; i++)
        printf(" %3.0f-%3.0fms %5.1f", tw[i] * 1000, tw[i + 1] * 1000,
               20 * log10(Rms(out, tw[i] * sr, tw[i + 1] * sr) + 1e-9));
    printf("\n");

    /* settled pitch: PITCH knob around the 0 V note, plus FINE */
    float range = c.alt2[1] >= 0.5f ? 60.f : 24.f;
    float note  = c.note + (c.p[1] - 0.5f) * range + (c.alt[1] * 2.f - 1.f);
    double f0   = 440.0 * pow(2.0, (note - 69.0) / 12.0);
    const struct
    {
        const char* name;
        float       a, b;
    } win[] = {{"attack 30-90ms", 0.03f, 0.09f}, {"body 100-250ms", 0.1f, 0.25f}};
    for(auto& w : win)
    {
        int    a = w.a * sr, b = w.b * sr;
        double h1 = Mag(out, a, b, f0, sr), above = 0, all = h1 * h1;
        printf("%-15s f0 %.1f Hz  H2..H8 dB re H1:", w.name, f0);
        for(int h = 2; h <= 8; h++)
        {
            double m = Mag(out, a, b, f0 * h, sr);
            above += m * m;
            all += m * m;
            printf(" %5.1f", 20 * log10(m / h1 + 1e-9));
        }
        printf("   above-H1 share %.0f%%\n", 100.0 * above / all);
    }

    int   h  = hits[2];
    float mj = 0;
    for(int i = h - 96; i < h + 400; i++)
        mj = fmaxf(mj, fabsf(out[i] - out[i - 1]));
    printf("max jump around retrigger %.3f\n", mj);
    return 0;
}
