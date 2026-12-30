// noteplay <dir> <device> <out.raw>
// Development tool: plays notes read from stdin, one per line "channel program key velocity" (program -1 = none, as
// on the rhythm channel), each 0.6 s on and 0.4 s off, on <device> (gm, mt32: with or without ROMs as found). Mono
// 16-bit 44.1 kHz.
#include "audio.h"
#include <cstdio>
#include <cstdlib>
using namespace jones;

int main(int argc, char **argv) {
	if (argc < 4) { fprintf(stderr, "usage: %s <dir> <device> <out.raw>\n", argv[0]); return 2; }
	ResourceManager rm;
	if (!rm.open(argv[1])) { fprintf(stderr, "%s\n", rm.error().c_str()); return 1; }
	SoundSystem sys(rm);
	auto s = sys.makeOutput(argv[2]);
	if (!s) { fprintf(stderr, "no device %s\n", argv[2]); return 1; }
	std::vector<int16_t> out, buf;
	auto run = [&](int frames) {
		buf.assign((size_t)frames * 2, 0);
		for (int i = 0; i < frames; i += 512) s->render(&buf[(size_t)i * 2], std::min(512, frames - i));
		for (int i = 0; i < frames; i++) out.push_back((int16_t)((buf[i * 2] + buf[i * 2 + 1]) / 2));
	};
	for (int ch = 0; ch < 16; ch++) s->control(ch, 7, 100);
	run(kSampleRate / 10);   // settle
	out.clear();
	// JONES_NOTE_MS="on,off": note length and gap in ms (default 600,400)
	int onMs = 600, offMs = 400;
	if (const char *e = getenv("JONES_NOTE_MS")) sscanf(e, "%d,%d", &onMs, &offMs);
	int ch, prog, key, vel;
	while (scanf("%d %d %d %d", &ch, &prog, &key, &vel) == 4) {
		if (prog >= 0) s->program(ch, prog);
		s->noteOn(ch, key, vel);
		run(kSampleRate * onMs / 1000);
		s->noteOff(ch, key);
		run(kSampleRate * offMs / 1000);
	}
	FILE *f = fopen(argv[3], "wb");
	fwrite(out.data(), 2, out.size(), f);
	fclose(f);
}
