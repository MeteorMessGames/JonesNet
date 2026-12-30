// timbrematch <dir> <patch> <velocity> <key,key,...> <out.raw>
// Plays MT-32 patch <patch> through Munt (the user's ROMs), then through the GM soundfont as every GM program at
// three octaves, the same notes each time, into <out.raw>: mono 16-bit, 44.1 kHz, segment 0 = the MT-32, then
// program 0..127 x shift -12, 0, +12. A script scores the segments against the first (closest GM instrument per patch).
// Prints the patch's description and the segment length in frames.
#include "audio.h"
#include "log.h"
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <sstream>
using namespace jones;

static const int kOn = kSampleRate * 8 / 10, kOff = kSampleRate / 2;

static void play(Synth &s, int prog, const std::vector<int> &keys, int vel, std::vector<int16_t> &out) {
	const int ch = 1;
	s.program(ch, prog);
	s.control(ch, 7, 100);
	std::vector<int16_t> buf;
	auto run = [&](int frames, bool keep) {
		buf.assign((size_t)frames * 2, 0);
		for (int i = 0; i < frames; i += 512) s.render(&buf[(size_t)i * 2], std::min(512, frames - i));
		if (keep) for (int i = 0; i < frames; i++) out.push_back((int16_t)((buf[i * 2] + buf[i * 2 + 1]) / 2));
	};
	run(kSampleRate / 20, false);   // the program change settles
	for (int k : keys) {
		s.noteOn(ch, k, vel);
		run(kOn, true);
		s.noteOff(ch, k);
		run(kOff, true);
	}
	s.silence(ch);
	run(kSampleRate / 5, false);
}

int main(int argc, char **argv) {
	if (argc < 6) { fprintf(stderr, "usage: %s <dir> <patch> <velocity> <keys> <out.raw>\n", argv[0]); return 2; }
	ResourceManager rm;
	if (!rm.open(argv[1])) { fprintf(stderr, "%s\n", rm.error().c_str()); return 1; }
	const int patch = atoi(argv[2]), vel = atoi(argv[3]);
	std::vector<int> keys;
	std::stringstream ks(argv[4]);
	for (std::string k; std::getline(ks, k, ',');) keys.push_back(atoi(k.c_str()));
	SoundSystem sys(rm);
	auto mt = sys.makeOutput("mt32");
	if (!mt || sys.patchInfo(patch).empty()) { fprintf(stderr, "no MT-32 (ROMs?) or patch bank\n"); return 1; }
	setenv("JONES_MT32_ROMS", "/nonexistent", 1);   // the GM output: the soundfont
	std::vector<int16_t> out;
	play(*mt, patch, keys, vel, out);
	const size_t seg = out.size();
	for (int prog = 0; prog < 128; prog++)
		for (int shift : {-12, 0, 12}) {
			sys.setGmTune(patch, prog, shift, 1.0f);
			auto gm = sys.makeOutput("gm");
			if (!gm) { fprintf(stderr, "no soundfont\n"); return 1; }
			play(*gm, patch, keys, vel, out);
		}
	FILE *f = fopen(argv[5], "wb");
	fwrite(out.data(), 2, out.size(), f);
	fclose(f);
	printf("%s\nsegment %zu\n", sys.patchInfo(patch).c_str(), seg);
}
