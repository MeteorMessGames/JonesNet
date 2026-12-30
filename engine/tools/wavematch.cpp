// wavematch <dir> <patch> <velocity> <keys> <out.raw> <specs> <wave>
// Development tool (needs the MT-32 ROMs): finds a soundfont stand-in for MT-32 PCM wave <wave> as the game's patch
// <patch> uses it. Segment 0 of <out.raw> is the patch through Munt with the ROMs; then one segment per candidate
// (printed as "bank preset key", or "- - -" if the soundfont has none there) through Munt without ROMs, with the
// candidate for <wave> and the stand-ins in <specs> for the others (lines: wave bank preset key loop length rms f60
// speedPitch; the line for <wave> gives its measurements). Mono 16-bit 44.1 kHz, as timbrematch.
#include "audio.h"
#include <array>
#include <cstdio>
#include <cstdlib>
#include <fstream>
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
	run(kSampleRate / 20, false);
	for (int k : keys) { s.noteOn(ch, k, vel); run(kOn, true); s.noteOff(ch, k); run(kOff, true); }
}

int main(int argc, char **argv) {
	if (argc < 8) { fprintf(stderr, "usage: %s <dir> <patch> <vel> <keys> <out.raw> <specs> <wave>\n", argv[0]); return 2; }
	ResourceManager rm;
	if (!rm.open(argv[1])) { fprintf(stderr, "%s\n", rm.error().c_str()); return 1; }
	const int patch = atoi(argv[2]), vel = atoi(argv[3]), wave = atoi(argv[7]);
	std::vector<int> keys;
	std::stringstream ks(argv[4]);
	for (std::string k; std::getline(ks, k, ',');) keys.push_back(atoi(k.c_str()));
	std::vector<Mt32WaveSpec> specs;
	Mt32WaveSpec me{};
	bool haveMe = false;
	std::ifstream sf(argv[6]);
	for (std::string line; std::getline(sf, line);) {
		Mt32WaveSpec s{};
		int loop;
		if (sscanf(line.c_str(), "%d %d %d %d %d %d %f %f %d", &s.wave, &s.bank, &s.preset, &s.key, &loop, &s.length, &s.rms, &s.f60, &s.speedPitch) != 9) continue;
		s.loop = loop != 0;
		if (s.wave == wave) { me = s; haveMe = true; } else if (s.bank >= 0) specs.push_back(s);
	}
	if (!haveMe) { fprintf(stderr, "no measurements for wave %d\n", wave); return 1; }
	SoundSystem sys(rm);
	auto mt = sys.makeOutput("mt32");
	if (!mt) { fprintf(stderr, "no MT-32 ROMs\n"); return 1; }
	std::vector<int16_t> out;
	play(*mt, patch, keys, vel, out);
	const size_t seg = out.size();
	std::vector<Mt32Wave> fixed;
	for (const Mt32WaveSpec &s : specs) { Mt32Wave w; if (sys.soundfontWave(s, w)) fixed.push_back(w); }
	std::vector<std::array<int, 3>> cands;
	for (int p = 0; p < 128; p++) for (int k : {36, 48, 60, 72, 84}) cands.push_back({0, p, k});
	for (int k = 27; k <= 87; k++) cands.push_back({128, 0, k});
	for (auto &c : cands) {
		Mt32WaveSpec s = me;
		s.bank = c[0]; s.preset = c[1]; s.key = c[2];
		Mt32Wave w;
		std::vector<Mt32Wave> waves = fixed;
		const bool ok = sys.soundfontWave(s, w);
		if (ok) waves.push_back(w);
		if (ok) {
			auto la = sys.makeNoRomMt32(waves);
			play(*la, patch, keys, vel, out);
			printf("%d %d %d\n", c[0], c[1], c[2]);
		} else {
			out.resize(out.size() + seg, 0);
			printf("- - -\n");
		}
	}
	FILE *f = fopen(argv[5], "wb");
	fwrite(out.data(), 2, out.size(), f);
	fclose(f);
	fprintf(stderr, "segment %zu\n", seg);
}
