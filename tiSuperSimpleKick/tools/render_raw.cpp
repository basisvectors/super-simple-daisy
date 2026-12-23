/* render_raw.cpp — renders one scenario of the real kick engine as raw
 * float32 on stdout, for tools/compare_js.js (checks web/kick_engine.js).
 * stdin: sr  base[6]  alt[6]  alt2[6]  seconds  ntrig  (t accent)*ntrig
 * Controls go in every 32 samples and gates are 150 ms, as on the module.
 *   c++ -std=c++17 -O1 -Itools -I. tools/render_raw.cpp kick_voice.cpp -o /tmp/kick_raw */
#include "ti_voice.h"
#include <cstdio>
#include <vector>
using namespace ti;
int main()
{
    Ctl c{};
    float sec;
    int   n;
    if(scanf("%f", &c.sr) != 1) return 1;
    for(float* a : {c.p, c.alt, c.alt2})
        for(int i = 0; i < kNumKnobs; i++) scanf("%f", &a[i]);
    scanf("%f %d", &sec, &n);
    std::vector<float> tt(n);
    std::vector<int>   ac(n);
    for(int i = 0; i < n; i++) scanf("%f %d", &tt[i], &ac[i]);
    alignas(8) static unsigned char mem[kKickVoiceBytes];
    Voice* v = CreateKickVoice(mem, sizeof mem);
    v->Init(c.sr);
    c.note = 36.f;
    long total = (long)(sec * c.sr), gate_len = (long)(0.15f * c.sr);
    bool prev = false;
    for(long s = 0; s < total; s += 32)
    {
        bool g = false, acc = false;
        for(int i = 0; i < n; i++)
        {
            long st = (long)(tt[i] * c.sr);
            if(s >= st && s < st + gate_len) { g = true; acc = ac[i]; }
        }
        c.gate = c.gate_jack = g;
        c.gate_on  = g && !prev;
        c.gate_off = !g && prev;
        c.accent   = acc;
        prev       = g;
        v->SetControls(c);
        for(int i = 0; i < 32; i++)
        {
            float l, r;
            v->Process(l, r);
            fwrite(&l, 4, 1, stdout);
        }
    }
    return 0;
}
