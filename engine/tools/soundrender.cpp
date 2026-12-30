// soundrender <dir> <sound#> <device key> <seconds> <out.wav>: renders a sound offline for checking.
#include "audio.h"
#include "log.h"
#include <cmath>
#include <cstdio>
#include <cstdlib>
using namespace jones;
int main(int argc, char **argv) {
	if (argc < 6) { fprintf(stderr, "usage: %s <dir> <sound#> <device> <seconds> <out.wav>\n", argv[0]); return 2; }
	if (getenv("JONES_LOG")) log::open(getenv("JONES_LOG"));
	ResourceManager rm;
	if (!rm.open(argv[1])) { fprintf(stderr, "%s\n", rm.error().c_str()); return 1; }
	SoundSystem sys(rm);
	// JONES_GM_TUNE="patch:prog:shift:gain,...": GM instrument choices to try (see timbrematch)
	if (const char *t = getenv("JONES_GM_TUNE"))
		for (const char *q = t; *q;) {
			int pa, pr, sh; float g; int n = 0;
			if (sscanf(q, "%d:%d:%d:%f%n", &pa, &pr, &sh, &g, &n) == 4) sys.setGmTune(pa, pr, sh, g);
			q += n ? n : 1;
			if (*q == ',') q++;
		}
	std::string used = sys.selectMusic(argv[3]);
	printf("device %s, soundfont %s\n", used.c_str(), sys.soundfontInUse().c_str());
	sys.masterVolume(getenv("JONES_MASTER") ? atoi(getenv("JONES_MASTER")) : 15);   // the game sets 12
	int h = sys.init(atoi(argv[2]));
	sys.play(h, 1, 127);
	int frames = (int)(atof(argv[4]) * kSampleRate);
	std::vector<int16_t> pcm((size_t)frames * 2);
	for (int i = 0; i < frames; i += 1024) sys.render(&pcm[(size_t)i * 2], std::min(1024, frames - i));
	double sum = 0; int peak = 0;
	for (int16_t s : pcm) { sum += (double)s * s; peak = std::max(peak, std::abs((int)s)); }
	printf("rms %.0f peak %d playing-after %d\n", std::sqrt(sum / pcm.size()), peak, (int)sys.isPlaying(h));
	FILE *f = fopen(argv[5], "wb");
	uint32_t dataLen = (uint32_t)pcm.size() * 2, rate = kSampleRate, br = rate * 4, riff = 36 + dataLen, fmt = 16;
	uint16_t pcmf = 1, ch = 2, ba = 4, bits = 16;
	fwrite("RIFF", 1, 4, f); fwrite(&riff, 4, 1, f); fwrite("WAVEfmt ", 1, 8, f); fwrite(&fmt, 4, 1, f);
	fwrite(&pcmf, 2, 1, f); fwrite(&ch, 2, 1, f); fwrite(&rate, 4, 1, f); fwrite(&br, 4, 1, f); fwrite(&ba, 2, 1, f); fwrite(&bits, 2, 1, f);
	fwrite("data", 1, 4, f); fwrite(&dataLen, 4, 1, f); fwrite(pcm.data(), 2, pcm.size(), f);
	fclose(f);
}
