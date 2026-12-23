/* Host stub of the few DaisySP pieces kick_voice.cpp uses, so the engine
 * compiles on a desktop for tools/host_render.cpp. Keep in step with
 * DaisySP: mtof is exact, DcBlock is a copy of daisysp::DcBlock (fixed 0.99 pole, whatever the
 * sample rate — at 96 kHz that is a ~150 Hz high-pass, which is why the
 * engine no longer uses it). */
#pragma once
#include <math.h>
#define TWOPI_F 6.28318530718f
namespace daisysp
{
inline float mtof(float m) { return 440.f * powf(2.f, (m - 69.f) / 12.f); }
class DcBlock
{
  public:
    void  Init(float) { x1_ = y1_ = 0.f; }
    float Process(float x)
    {
        float y = x - x1_ + 0.99f * y1_;
        x1_     = x;
        y1_     = y;
        return y;
    }

  private:
    float x1_, y1_;
};
} // namespace daisysp
