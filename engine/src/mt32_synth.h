// Roland MT-32 music through Munt's emulation of the real module (third_party/mt32emu), driven as Sierra's mt32.drv
// drives the hardware: the same instrument upload from patch.001 at start-up, the same controllers passed through.
// Needs the user's own MT-32 ROM images; without them the MT-32 choice falls back to the soundfont.
#pragma once
#include "audio.h"
#include <memory>
#include <string>
#include <vector>

namespace jones {

// The control and PCM ROM files found in dirs (control first), or empty strings.
struct Mt32Roms { std::string control, pcm; };
Mt32Roms findMt32Roms(const std::vector<std::string> &dirs);

// patch: patch.001, the game's MT-32 bank. Returns nullptr if the ROMs cannot be loaded.
std::unique_ptr<Synth> makeMt32Synth(const Mt32Roms &roms, const std::vector<uint8_t> &patch);

// Without ROM files: Munt's synthesis with a control image the program writes and stand-in samples for the waves the
// game's own timbres use. samples: mono at 32 kHz, -1..1; pitch: the wave table's pitch value (4096 per octave,
// 20480 = the wave's own speed at key 60). Only the game's uploaded timbres sound; the module's built-in ones are blank.
std::unique_ptr<Synth> makeMt32SynthNoRom(const std::vector<Mt32Wave> &waves, const std::vector<Mt32Timbre> &timbres, const std::vector<uint8_t> &patch);

} // namespace jones
