// Pulls samples from a SoundSystem and plays them through SDL audio.
#pragma once
#include "audio.h"

namespace jones {
class AudioOut {
public:
	~AudioOut();
	bool open(SoundSystem *sys);
private:
	unsigned _dev = 0;
};
}
