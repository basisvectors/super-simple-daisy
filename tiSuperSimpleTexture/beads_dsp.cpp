/** beads_dsp.cpp — builds the vendored Mutable Instruments sources.
 *
 *  libDaisy's Makefile only knows about .cpp files, and the upstream files
 *  are .cc. Rather than rename them (and make every future diff against
 *  upstream noisy) each one is pulled in from here, untouched.
 *
 *  synth.cc (the wavetable synth) is deliberately left out — see README.
 */
#include "stmlib/dsp/units.cc"
#include "stmlib/utils/random.cc"

#include "beads/dsp/mu_law.cc"
#include "beads/dsp/delay_clock.cc"
#include "beads/dsp/trigger_generator.cc"
#include "beads/dsp/delay_controller.cc"
#include "beads/dsp/processor.cc"
