// CMS / Game Blaster (two SAA1099) and Tandy / IBM PS/1 (SN76496) music, played the way Sierra's
// SCI1 drivers (cms.drv, tandy3v.drv, ibmps1.drv) play it: the same voice assignment, envelopes from
// patch.101, pitch tables and volume arithmetic, written as register writes to emulated chips.
#pragma once
#include "audio.h"
#include <memory>
#include <vector>

namespace jones {

// patch: the game's patch.101 resource. Returns nullptr when it is missing or too short.
// cd: follow the CD driver revisions (false: the floppy ones, quirks included)
std::unique_ptr<Synth> makeCmsSynth(const std::vector<uint8_t> &patch, bool cd = true);
std::unique_ptr<Synth> makeTandySynth(const std::vector<uint8_t> &patch, bool ps1 = false, bool cd = true);   // ps1: ibmps1.drv's volume curve
// PC speaker (std.drv): needs no patch.
std::unique_ptr<Synth> makeSpeakerSynth(bool cd = true);

} // namespace jones
