/** host_render.cpp — offline tests + demo renders for Tarab Tape Delay
 *
 *  Runs the exact DSP headers the firmware uses, on the computer:
 *      c++ -O2 -std=c++17 -I.. host_render.cpp -o host_render
 *      ./host_render <outdir>
 *
 *  1. stability sweep: every Mode x Style x Intensity (incl. 130 %), with
 *     Hold / reverse gestures, mode + style changes mid-stream: no NaN/Inf,
 *     reports peak level and residual level after the input stops
 *  2. spring voicings: impulse response stats (RT60 per band, spectrum)
 *  3. demo WAVs (plucks / chords / drums through a set of patches)
 *  4. throughput (host-relative cost per sample)
 */
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include "magnetic_machine.h"

using namespace tarab;

static const float SR = 48000.f;
static const int   BLK = 16;

// ---------------------------------------------------------------------------
static void WriteWav(const std::string& path, const std::vector<float>& L, const std::vector<float>& R)
{
    FILE* f = fopen(path.c_str(), "wb");
    if(!f)
        return;
    uint32_t n = (uint32_t)L.size(), bytes = n * 4, sr = (uint32_t)SR;
    auto     w32 = [&](uint32_t v) { fwrite(&v, 4, 1, f); };
    auto     w16 = [&](uint16_t v) { fwrite(&v, 2, 1, f); };
    fwrite("RIFF", 1, 4, f);
    w32(36 + bytes);
    fwrite("WAVEfmt ", 1, 8, f);
    w32(16);
    w16(1);
    w16(2);
    w32(sr);
    w32(sr * 4);
    w16(4);
    w16(16);
    fwrite("data", 1, 4, f);
    w32(bytes);
    for(uint32_t i = 0; i < n; i++)
    {
        int16_t s[2] = {(int16_t)lrintf(clampf(L[i], -1.f, 1.f) * 32767.f),
                        (int16_t)lrintf(clampf(R[i], -1.f, 1.f) * 32767.f)};
        fwrite(s, 2, 2, f);
    }
    fclose(f);
}

struct Rig
{
    MagneticTape*   tape;
    MagneticMachine m;
    Rig()
    {
        tape = new MagneticTape();
        m.Init(SR, tape);
    }
    ~Rig() { delete tape; }
};

/** runs a param-schedule over an input; returns stereo output */
template <typename Sched>
static void Run(Rig& rig, const std::vector<float>& in, Sched sched, std::vector<float>& L, std::vector<float>& R)
{
    size_t n = in.size();
    L.assign(n, 0.f);
    R.assign(n, 0.f);
    MachineParams p;
    for(size_t b = 0; b < n; b += BLK)
    {
        sched(p, b);
        rig.m.SetParams(p, BLK);
        for(size_t i = b; i < b + BLK && i < n; i++)
            rig.m.Process(in[i], in[i], L[i], R[i]);
    }
}

// --- test material -----------------------------------------------------------
static uint32_t g_rng = 12345;
static float    Rnd()
{
    g_rng = g_rng * 1664525u + 1013904223u;
    return (float)(int32_t)g_rng * 4.6566129e-10f;
}

/** Karplus-Strong plucks, a little melody, ~ -6 dBFS peaks */
static std::vector<float> Plucks(float secs, float bpm)
{
    std::vector<float> o((size_t)(secs * SR), 0.f);
    const float        notes[] = {57, 60, 64, 67, 69, 67, 64, 62};
    size_t             step    = (size_t)(60.f / bpm * SR);
    int                k       = 0;
    for(size_t t0 = 0; t0 + SR < o.size() * 0.45f; t0 += step, k++)
    {
        float              f   = 440.f * powf(2.f, (notes[k % 8] - 69.f) / 12.f);
        int                len = (int)(SR / f);
        std::vector<float> buf(len);
        for(auto& v : buf)
            v = Rnd() * 0.5f;
        int idx = 0;
        for(size_t i = 0; i < (size_t)(SR * 1.2f) && t0 + i < o.size(); i++)
        {
            int   j  = (idx + 1) % len;
            float v  = buf[idx];
            buf[idx] = 0.497f * (buf[idx] + buf[j]);
            idx      = j;
            o[t0 + i] += v;
        }
    }
    return o;
}

/** drum-ish hits: kick + snare noise, ~ 0 dBFS peaks (hot eurorack level) */
static std::vector<float> Drums(float secs, float bpm)
{
    std::vector<float> o((size_t)(secs * SR), 0.f);
    size_t             step = (size_t)(60.f / bpm * SR);
    int                k    = 0;
    for(size_t t0 = 0; t0 < o.size() * 0.4f; t0 += step, k++)
    {
        bool snare = k & 1;
        for(size_t i = 0; i < (size_t)(0.3f * SR) && t0 + i < o.size(); i++)
        {
            float t = i / SR;
            float v = snare ? Rnd() * expf(-t * 25.f) * 0.8f
                            : sinf(kTwoPi * (50.f * t + 90.f * (1.f - expf(-t * 30.f)) / 30.f))
                                  * expf(-t * 9.f);
            o[t0 + i] += v * 0.95f;
        }
    }
    return o;
}

static float Peak(const std::vector<float>& x, size_t a = 0, size_t b = 0)
{
    if(!b)
        b = x.size();
    float p = 0.f;
    for(size_t i = a; i < b; i++)
        p = fmaxf(p, fabsf(x[i]));
    return p;
}
static float Rms(const std::vector<float>& x, size_t a, size_t b)
{
    double s = 0;
    for(size_t i = a; i < b; i++)
        s += (double)x[i] * x[i];
    return (float)sqrt(s / (double)(b - a));
}
static bool Finite(const std::vector<float>& x)
{
    for(float v : x)
        if(!std::isfinite(v))
            return false;
    return true;
}
static float Db(float x) { return 20.f * log10f(fmaxf(x, 1e-9f)); }

// ---------------------------------------------------------------------------
static int StabilitySweep()
{
    printf("\n== stability sweep (plucks in, 4 s; residual = last 1 s) ==\n");
    const char* sname[] = {"LoFi", "201 ", "Old ", "Dark"};
    auto        in      = Plucks(4.f, 140.f);
    int         fails   = 0;
    Rig         rig;
    for(int st = 0; st < 4; st++)
    {
        for(float is : {0.615385f, 0.769231f, 1.0f})
        {
            printf("%s int %3.0f%%  peak/residual dB by mode:", sname[st], is * 130.f);
            for(int mode = 1; mode <= 12; mode++)
            {
                std::vector<float> L, R;
                Run(rig,
                    in,
                    [&](MachineParams& p, size_t) {
                        p.style     = st;
                        p.mode      = mode;
                        p.intensity = is;
                        p.mix       = 1.f;
                        p.delay_ms  = 180.f;
                    },
                    L,
                    R);
                bool  ok  = Finite(L) && Finite(R);
                float pk  = fmaxf(Peak(L), Peak(R));
                float res = Rms(L, L.size() - (size_t)SR, L.size());
                if(!ok || pk > 1.5f)
                    fails++;
                printf(" %s%.0f/%.0f", ok ? "" : "NAN!", Db(pk), Db(res));
            }
            printf("\n");
        }
    }

    printf("\n== gestures: hold, reverse, mode/style/time sweeps mid-stream ==\n");
    {
        auto               in2 = Drums(12.f, 100.f);
        std::vector<float> L, R;
        Run(rig,
            in2,
            [&](MachineParams& p, size_t b) {
                float t     = b / SR;
                p.mix       = 0.7f;
                p.intensity = 0.7f;
                p.mode      = 1 + ((int)(t * 2.f) % 12);
                p.style     = ((int)(t / 3.f)) % 4;
                p.delay_ms  = 60.f + 900.f * (0.5f + 0.5f * sinf(t * 0.9f));
                p.hold      = (t > 3.f && t < 6.f);
                p.reverse   = (t > 5.f && t < 9.f);
                p.wow       = 1.f;
                p.character = 0.9f;
                p.noise     = 100.f;
            },
            L,
            R);
        bool ok = Finite(L) && Finite(R);
        printf("finite %s  peak %.1f dB\n", ok ? "yes" : "NO", Db(fmaxf(Peak(L), Peak(R))));
        if(!ok)
            fails++;
    }

    printf("\n== hold sustain: 1 s of plucks then Hold for 8 s (level drift) ==\n");
    for(int mode : {1, 4, 8, 11})
    {
        auto               in3 = Plucks(10.f, 240.f);
        std::vector<float> L, R;
        for(size_t i = (size_t)(1.2f * SR); i < in3.size(); i++)
            in3[i] = 0.f;
        Run(rig,
            in3,
            [&](MachineParams& p, size_t b) {
                p.mode     = mode;
                p.mix      = 1.f;
                p.delay_ms = 400.f;
                p.hold     = b > (size_t)(1.0f * SR);
            },
            L,
            R);
        printf("mode %2d  rms @2s %.1f dB  @9s %.1f dB  peak %.1f dB\n",
               mode,
               Db(Rms(L, 2 * SR, 3 * SR)),
               Db(Rms(L, 9 * SR, 10 * SR - 1)),
               Db(Peak(L)));
    }

    printf("\n== self-oscillation at 130%% (silence in, noise on) ==\n");
    for(int st = 0; st < 4; st++)
    {
        std::vector<float> in4((size_t)(8 * SR), 0.f), L, R;
        Run(rig,
            in4,
            [&](MachineParams& p, size_t) {
                p.style     = st;
                p.intensity = 1.f;
                p.mix       = 1.f;
                p.delay_ms  = 120.f;
            },
            L,
            R);
        printf("%s  rms last 1 s %.1f dB  peak %.1f dB  finite %d\n",
               sname[st],
               Db(Rms(L, 7 * SR, 8 * SR)),
               Db(Peak(L)),
               Finite(L));
    }

    printf("\n== idle noise floor (silence in, defaults: noise 50%%, int 80%%) ==\n");
    {
        std::vector<float> in5((size_t)(6 * SR), 0.f), L, R;
        const char* lbl[] = {"defaults", "noise 0", "noise 25", "mix 0 (dry only)", "int 0"};
        for(int v = 0; v < 5; v++)
        {
            Rig rg;
            Run(rg,
                in5,
                [&](MachineParams& p, size_t) {
                    if(v == 1)
                        p.noise = 0.f;
                    if(v == 2)
                        p.noise = 25.f;
                    if(v == 3)
                        p.mix = 0.f;
                    if(v == 4)
                        p.intensity = 0.f;
                },
                L,
                R);
            printf("%-18s rms %.1f dBFS\n", lbl[v], Db(Rms(L, 3 * SR, 6 * SR)));
        }
    }
    return fails;
}

// ---------------------------------------------------------------------------
static float BandRt60(const std::vector<float>& x, float lo, float hi)
{
    /* 2nd-order band-pass (RBJ) then Schroeder integration, -5..-25 dB */
    float w0 = kTwoPi * sqrtf(lo * hi) / SR, bw = log2f(hi / lo);
    float al = sinf(w0) * sinhf(logf(2.f) / 2.f * bw * w0 / sinf(w0));
    float b0 = al, b2 = -al, a0 = 1 + al, a1 = -2 * cosf(w0), a2 = 1 - al;
    std::vector<double> e(x.size());
    float x1 = 0, x2 = 0, y1 = 0, y2 = 0;
    for(size_t i = 0; i < x.size(); i++)
    {
        float y = (b0 * x[i] + b2 * x2 - a1 * y1 - a2 * y2) / a0;
        x2      = x1;
        x1      = x[i];
        y2      = y1;
        y1      = y;
        e[i]    = (double)y * y;
    }
    for(size_t i = e.size() - 1; i-- > 0;)
        e[i] += e[i + 1];
    size_t i5 = 0, i25 = 0;
    for(size_t i = 0; i < e.size(); i++)
    {
        double db = 10 * log10(e[i] / e[0] + 1e-30);
        if(!i5 && db < -5)
            i5 = i;
        if(!i25 && db < -25)
        {
            i25 = i;
            break;
        }
    }
    return i25 > i5 ? (float)(i25 - i5) / SR * 3.f : NAN;
}

static void SpringStats(const std::string& dir)
{
    printf("\n== spring voicings (impulse response) ==\n");
    const char* nm[] = {"Dub  ", "Dark ", "Metal", "Shiny"};
    for(int t = 0; t < NUM_SPRINGS; t++)
    {
        SpringTank* s = new SpringTank();
        s->Init(SR);
        s->SetType(t);
        float l, r;
        for(int i = 0; i < 4800; i++) /* settle the voice-change fade */
            s->Process(0.f, 0.f, l, r);
        std::vector<float> L((size_t)(6 * SR)), R(L.size());
        for(size_t i = 0; i < L.size(); i++)
            s->Process(i == 0 ? 1.f : 0.f, 0.f, L[i], R[i]);
        double c = 0, pl = 0, pr = 0;
        for(size_t i = 0; i < L.size(); i++)
        {
            c += (double)L[i] * R[i];
            pl += (double)L[i] * L[i];
            pr += (double)R[i] * R[i];
        }
        printf("%s RT60 100-400 %.2f  400-1.5k %.2f  1.5k-4k %.2f  4k-8k %.2f   L/R corr %.2f  finite %d\n",
               nm[t],
               BandRt60(L, 100, 400),
               BandRt60(L, 400, 1500),
               BandRt60(L, 1500, 4000),
               BandRt60(L, 4000, 8000),
               c / sqrt(pl * pr + 1e-30),
               Finite(L) && Finite(R));
        float pk = fmaxf(Peak(L), Peak(R));
        for(auto& v : L)
            v *= 0.5f / pk;
        for(auto& v : R)
            v *= 0.5f / pk;
        WriteWav(dir + "/spring_ir_" + std::to_string(t) + ".wav", L, R);
        delete s;
    }
}

// ---------------------------------------------------------------------------
static void Demos(const std::string& dir)
{
    printf("\n== demo renders -> %s ==\n", dir.c_str());
    struct Demo
    {
        const char* name;
        int         mode, style, spring;
        float       time, inten, wow, chr, noise, rvb;
        bool        drums;
    };
    const Demo demos[] = {
        {"01_default_mode5_201", 5, STYLE_201, SPRING_DUB, 250, 0.615385f, 0.25f, 0.25f, 50, 1.f, false},
        {"02_mode11_all_heads_dub", 11, STYLE_201, SPRING_DUB, 330, 0.7f, 0.3f, 0.3f, 50, 1.2f, true},
        {"03_mode4_heads23_old", 4, STYLE_OLD, SPRING_DUB, 280, 0.72f, 0.5f, 0.5f, 60, 1.f, false},
        {"04_lofi_wobbly", 1, STYLE_LOFI, SPRING_DUB, 400, 0.65f, 0.9f, 0.8f, 80, 1.f, false},
        {"05_dark_runaway_120pct", 9, STYLE_DARK, SPRING_DARK, 210, 0.93f, 0.4f, 0.4f, 60, 1.f, true},
        {"06_mode12_spring_only_metal", 12, STYLE_201, SPRING_METAL, 250, 0.6f, 0.25f, 0.25f, 50, 1.5f, true},
        {"07_shiny_spring_mode8", 8, STYLE_201, SPRING_SHINY, 190, 0.66f, 0.3f, 0.3f, 50, 1.3f, false},
    };
    for(const Demo& d : demos)
    {
        Rig  rig;
        auto in = d.drums ? Drums(12.f, 96.f) : Plucks(12.f, 110.f);
        std::vector<float> L, R;
        Run(rig,
            in,
            [&](MachineParams& p, size_t) {
                p.mode      = d.mode;
                p.style     = d.style;
                p.spring    = d.spring;
                p.delay_ms  = d.time;
                p.intensity = d.inten;
                p.wow       = d.wow;
                p.character = d.chr;
                p.noise     = d.noise;
                p.reverb    = d.rvb;
                p.mix       = 0.5f;
            },
            L,
            R);
        printf("%-30s peak %.1f dB  finite %d\n", d.name, Db(fmaxf(Peak(L), Peak(R))), Finite(L));
        WriteWav(dir + "/" + d.name + ".wav", L, R);
    }

    /* gestures demo: hold, then reverse, with a slow time sweep */
    {
        Rig  rig;
        auto in = Plucks(16.f, 120.f);
        std::vector<float> L, R;
        Run(rig,
            in,
            [&](MachineParams& p, size_t b) {
                float t     = b / SR;
                p.mode      = 8;
                p.intensity = 0.7f;
                p.mix       = 0.55f;
                p.hold      = t > 4.f && t < 9.f;
                p.reverse   = t > 9.f;
                p.delay_ms  = t < 12.f ? 300.f : 300.f + (t - 12.f) * 120.f;
            },
            L,
            R);
        printf("%-30s peak %.1f dB  finite %d\n", "08_hold_then_reverse", Db(fmaxf(Peak(L), Peak(R))), Finite(L));
        WriteWav(dir + "/08_hold_then_reverse.wav", L, R);
    }
}

static void Throughput()
{
    Rig           rig;
    MachineParams p;
    p.mode    = 11;
    p.reverse = true;
    rig.m.SetParams(p, BLK);
    const int n = (int)(SR * 10);
    float     l, r, acc = 0.f;
    auto      t0 = std::chrono::high_resolution_clock::now();
    for(int i = 0; i < n; i++)
    {
        if(i % BLK == 0)
            rig.m.SetParams(p, BLK);
        rig.m.Process(Rnd() * 0.3f, Rnd() * 0.3f, l, r);
        acc += l;
    }
    auto   t1 = std::chrono::high_resolution_clock::now();
    double s  = std::chrono::duration<double>(t1 - t0).count();
    printf("\n== throughput (worst case: mode 11 + reverse) ==\n%.1f ns/sample on host (%.1fx realtime) [%g]\n",
           s / n * 1e9,
           10.0 / s,
           (double)acc);
}

int main(int argc, char** argv)
{
    std::string dir = argc > 1 ? argv[1] : ".";
    int         f   = StabilitySweep();
    SpringStats(dir);
    Demos(dir);
    Throughput();
    printf("\n%s (%d failures)\n", f ? "FAIL" : "OK", f);
    return f ? 1 : 0;
}
