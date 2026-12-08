#include <algorithm>
#include <cstdlib>
#include "audio_sdl.h"
#include <SDL.h>
#include "log.h"
#include <cstdio>

namespace jones {

static void callback(void *user, Uint8 *stream, int len) {
	static const bool stats = getenv("JONES_AUDIOSTATS") != nullptr;   // debugging: how long each buffer takes to make
	const uint64_t t0 = stats ? SDL_GetPerformanceCounter() : 0;
	static_cast<SoundSystem *>(user)->render(reinterpret_cast<int16_t *>(stream), len / 4);
	if (stats) {
		static uint64_t last = 0, n = 0; static double worst = 0, worstGap = 0, sum = 0;
		const uint64_t t1 = SDL_GetPerformanceCounter(); const double f = 1000.0 / SDL_GetPerformanceFrequency();
		double ms = (t1 - t0) * f, gap = last ? (t0 - last) * f : 0; last = t0;
		worst = std::max(worst, ms); worstGap = std::max(worstGap, gap); sum += ms;
		if (++n % 200 == 0) { LOGI("audio stats: buffer %.1f ms of sound, made in %.2f ms on average, worst %.2f ms; longest gap between buffers %.1f ms", len / 4 * 1000.0 / 44100, sum / 200, worst, worstGap); worst = worstGap = sum = 0; }
	}
}

bool AudioOut::open(SoundSystem *sys) {
	if (SDL_InitSubSystem(SDL_INIT_AUDIO) != 0) { fprintf(stderr, "SDL audio: %s\n", SDL_GetError()); return false; }
	SDL_AudioSpec want{}, have{};
	want.freq = kSampleRate; want.format = AUDIO_S16SYS; want.channels = 2; want.samples = 1024;
	want.callback = callback; want.userdata = sys;
	_dev = SDL_OpenAudioDevice(nullptr, 0, &want, &have, 0);
	if (!_dev) { fprintf(stderr, "SDL audio: %s\n", SDL_GetError()); return false; }
	LOGI("audio out: %s, %d Hz, %d frames a buffer", SDL_GetCurrentAudioDriver() ? SDL_GetCurrentAudioDriver() : "?", have.freq, have.samples);
	SDL_PauseAudioDevice(_dev, 0);
	return true;
}

AudioOut::~AudioOut() { if (_dev) SDL_CloseAudioDevice(_dev); }

} // namespace jones
