// AdLib / Sound Blaster FM music played the way Sierra's SCI1 driver (adl.drv) plays it: the same voice
// assignment, pitch table, volume curves and register writes, on the OPL2 emulator.
#pragma once
#include "audio.h"
#include <memory>
#include <vector>

namespace jones {

// bank: patch.003 (48 instruments of 28 bytes). cdDriver: the CD release's driver revision (its own velocity and
// level curves, bend per channel); false = the floppy release's driver (other velocity curve, no level curve,
// bend per voice).
std::unique_ptr<Synth> makeAdlibSynth(const std::vector<uint8_t> &bank, bool cdDriver, bool stereo = false);   // stereo: Pro Audio Spectrum, two chips

} // namespace jones
