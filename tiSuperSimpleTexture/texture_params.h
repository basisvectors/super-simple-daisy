/** texture_params.h — soft-takeover knob bank, 3 layers x 6 knobs
 *
 *  Same catch-on-move idea as ticomplexosc/ti_params.h, cut down to one mode:
 *  each layer remembers its own six values. When a layer becomes active its
 *  knobs are "unarmed" — the pot is ignored and the stored value stays put —
 *  until the pot is moved past kCatch, at which point it takes over. A pot
 *  that already agrees with the stored value takes over straight away.
 *
 *  Moved() additionally reports whether ANY pot has been turned since the
 *  layer came up, which is how the panel tells "held the button to reach a
 *  hidden knob" apart from "tapped the button".
 */

#pragma once

namespace texture
{
enum Layer
{
    LAYER_BASE = 0,
    LAYER_A, /**< left button held */
    LAYER_B, /**< right button held */
    NUM_LAYERS
};

static const int kNumKnobs = 6;

class ParamBank
{
  public:
    /** Movement (in knob travel, 0..1) needed to take over a slot. */
    static constexpr float kCatch = 0.02f;

    void Init()
    {
        for(int l = 0; l < NUM_LAYERS; l++)
            for(int p = 0; p < kNumKnobs; p++)
            {
                v_[l][p]     = 0.5f;
                armed_[l][p] = false;
            }
        for(int p = 0; p < kNumKnobs; p++)
            ref_[p] = 0.f;
        last_layer_ = LAYER_BASE;
        primed_     = false;
        moved_      = false;
    }

    /** Seed one layer's stored values (call once at boot). */
    void SetDefaults(int layer, const float* vals)
    {
        for(int p = 0; p < kNumKnobs; p++)
            v_[layer][p] = vals[p];
    }

    /** Once per block: the six knob positions and the layer now showing. */
    void Process(const float* knob, int layer)
    {
        if(!primed_)
        {
            /* first block ever: the plain layer takes the pots as they are,
             * even if a button happens to be held at power-up */
            for(int p = 0; p < kNumKnobs; p++)
            {
                v_[LAYER_BASE][p]     = knob[p];
                armed_[LAYER_BASE][p] = true;
                ref_[p]               = knob[p];
            }
            last_layer_ = LAYER_BASE;
            primed_     = true;
            return;
        }

        if(layer != last_layer_)
        {
            for(int p = 0; p < kNumKnobs; p++)
            {
                armed_[layer][p] = Abs(knob[p] - v_[layer][p]) <= kCatch;
                ref_[p]          = knob[p];
            }
            last_layer_ = layer;
            moved_      = false;
        }

        for(int p = 0; p < kNumKnobs; p++)
        {
            if(Abs(knob[p] - ref_[p]) > kCatch)
            {
                armed_[layer][p] = true;
                moved_           = true;
            }
            if(armed_[layer][p])
                v_[layer][p] = knob[p];
        }
    }

    /** Stored value of any slot, whether or not its layer is showing. */
    float Get(int layer, int p) const { return v_[layer][p]; }

    /** True once any pot has been turned since the current layer came up. */
    bool Moved() const { return moved_; }

  private:
    static float Abs(float x) { return x < 0.f ? -x : x; }

    float v_[NUM_LAYERS][kNumKnobs];
    bool  armed_[NUM_LAYERS][kNumKnobs];
    float ref_[kNumKnobs];
    int   last_layer_;
    bool  primed_;
    bool  moved_;
};

} // namespace texture
