# Project Name
TARGET = SuperSimpleTexture

# ---------------------------------------------------------------------------
# FLASH BUDGET. Built at -O2 this is 147 kB: 16 kB too big for the 128 kB
# internal flash. Two ways to build it:
#
#   A. optimise for size (the OPT line). Fits internal flash at ~95%, flashes with
#      a plain `make program-dfu`, but the grain code runs slower and there is
#      no room left to grow.
#
#   B. (current) run from the Daisy bootloader at full -O2 speed, with 480 kB
#      of space.
#      This is also the only way the wavetable synth mode (another ~100 kB of
#      tables) will ever fit.
#        1. once per module:
#             BOOT_BIN=../../libDaisy/core/dsy_bootloader_v6_2-intdfu-10ms.bin \
#             make program-boot
#           (the -10ms blob, not the default -2000ms one, or boot takes 2 s)
#        2. make clean && make && make program-dfu
#      To update later: power up with BOTH panel buttons held (the module
#      waits in the bootloader), then make program-dfu.
#      To go back to A: uncomment OPT, comment out APP_TYPE, and reflash.
#
# If both LEDs strobe together while it plays, the processor is running out
# of time (see kCpuWarnLoad) -- that is the cue to move to B.
# ---------------------------------------------------------------------------
# OPT = -Os
APP_TYPE = BOOT_SRAM

# The vendored Mutable Instruments code includes itself as "beads/dsp/..." and
# "stmlib/...", so the project folder has to be on the include path.
C_INCLUDES = -I.

# Sources. beads_dsp.cpp / beads_resources.cpp pull in the upstream .cc files.
CPP_SOURCES = SuperSimpleTexture.cpp beads_dsp.cpp beads_resources.cpp

# Library Locations
LIBDAISY_DIR = ../../libDaisy/
DAISYSP_DIR = ../../DaisySP/

# Core location, and generic Makefile.
SYSTEM_FILES_DIR = $(LIBDAISY_DIR)/core
include $(SYSTEM_FILES_DIR)/Makefile
