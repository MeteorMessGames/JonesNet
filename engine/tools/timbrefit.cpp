// timbrefit <dir> <patch> <velocities> <keys> <timbre index> <out.raw>
// Development tool: renders candidate timbres for built-in timbre <index> (0-127) as the game's patch <patch> plays
// it, through Munt without ROMs (stand-in waves as the game makes them), one per line of stdin (246 bytes as hex).
// Segment 0 is the patch through Munt with the ROMs if they are found (JONES_MT32_ROMS), else silence. Every note
// at every velocity: 0.8 s on (JONES_FIT_ON=<ms>), 0.5 s off. Mono 16-bit 44.1 kHz. Prints the segment length in frames.
#include "audio.h"
#include <cstdio>
#include <cstdlib>
#include <iostream>
#include <sstream>
#include <string>
using namespace jones;

static int kOn = kSampleRate * 8 / 10;   // JONES_FIT_ON=<ms> holds notes longer
static const int kOff = kSampleRate / 2;

static void play(Synth &s, int prog, const std::vector<int> &keys, const std::vector<int> &vels, std::vector<int16_t> &out) {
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
	for (int v : vels) for (int k : keys) { s.noteOn(ch, k, v); run(kOn, true); s.noteOff(ch, k); run(kOff, true); }
}

// JONES_FIT_LOG=a.log,b.log: instead of the note grid, the patch's own parts of those songs (JONES_MIDILOG logs: status,
// data1, data2, time in 44.1 kHz frames), JONES_FIT_SECS seconds (default 12) of each from the patch's first note.
struct Ev { int st, d1, d2; long t; };
static std::vector<std::vector<Ev>> parts;
static int fitSecs = 12;

// JONES_FIT_KEYS=42,46: the rhythm part's notes on those keys instead of the patch's parts.
static std::vector<bool> fitKeys;

static void loadParts(const char *files, int patch) {
	const bool rhythm = !fitKeys.empty();
	std::stringstream ss(files);
	for (std::string f; std::getline(ss, f, ',');) {
		FILE *fp = fopen(f.c_str(), "r");
		if (!fp) { fprintf(stderr, "no %s\n", f.c_str()); continue; }
		std::vector<Ev> all;
		unsigned st; int d1, d2; long t;
		while (fscanf(fp, "%x %d %d %ld", &st, &d1, &d2, &t) == 4) all.push_back({(int)st, d1, d2, t});
		fclose(fp);
		int prog[16]; for (int &x : prog) x = -1;
		long start = -1;
		for (const Ev &e : all) {
			const int c = e.st & 15, k = e.st >> 4;
			if (k == 0xC) prog[c] = e.d1;
			const bool mine = rhythm ? c == 9 && fitKeys[e.d1 & 127] : prog[c] == patch && c != 9;
			if (k == 0x9 && e.d2 > 0 && mine) { start = std::max(0L, e.t - kSampleRate / 10); break; }
		}
		if (start < 0) continue;
		// Controller state at the start, then the patch's channels' events in the window.
		for (int &x : prog) x = -1;
		std::vector<Ev> out;
		int cc[16][128]; for (auto &r : cc) for (int &x : r) x = -1;
		const long end = start + (long)fitSecs * kSampleRate;
		for (const Ev &e : all) {
			const int c = e.st & 15, k = e.st >> 4;
			if (e.t < start) {
				if (k == 0xC) prog[c] = e.d1;
				if (k == 0xB) cc[c][e.d1 & 127] = e.d2;
				continue;
			}
			if (e.t >= end) break;
			if (out.empty())
				for (int ch = 0; ch < 16; ch++) if ((ch == 9) == rhythm) for (int n = 0; n < 128; n++)
					if (cc[ch][n] >= 0 && n != 64) out.push_back({0xB0 | ch, n, cc[ch][n], 0});
			if (k == 0xC) { prog[c] = e.d1; continue; }
			if (rhythm) {
				if (c == 9 && (k == 0xB || ((k == 0x8 || k == 0x9) && fitKeys[e.d1 & 127]))) out.push_back({e.st, e.d1, e.d2, e.t - start});
				continue;
			}
			if (c == 9 || prog[c] != patch) { if (k == 0x8 || (k == 0x9 && e.d2 == 0)) out.push_back({e.st, e.d1, e.d2, e.t - start}); continue; }
			out.push_back({e.st, e.d1, e.d2, e.t - start});
		}
		parts.push_back(out);
	}
}

static void playParts(Synth &s, int patch, std::vector<int16_t> &out) {
	std::vector<int16_t> buf;
	for (const auto &ev : parts) {
		for (int ch = 0; ch < 16; ch++) if (ch != 9) { s.program(ch, patch); s.control(ch, 7, 100); }
		s.control(9, 7, 100);
		long now = 0;
		const long len = (long)fitSecs * kSampleRate;
		size_t i = 0;
		while (now < len) {
			while (i < ev.size() && ev[i].t <= now) {
				const Ev &e = ev[i++]; const int c = e.st & 15;
				switch (e.st >> 4) {
				case 0x9: if (e.d2) s.noteOn(c, e.d1, e.d2); else s.noteOff(c, e.d1); break;
				case 0x8: s.noteOff(c, e.d1); break;
				case 0xB: s.control(c, e.d1, e.d2); break;
				case 0xE: s.pitchBend(c, e.d1 | e.d2 << 7); break;
				}
			}
			long next = std::min(len, now + 512);
			if (i < ev.size()) next = std::min(next, std::max(now + 1, ev[i].t));
			const int n = (int)(next - now);
			buf.assign((size_t)n * 2, 0);
			s.render(buf.data(), n);
			for (int j = 0; j < n; j++) out.push_back((int16_t)((buf[j * 2] + buf[j * 2 + 1]) / 2));
			now = next;
		}
		for (int ch = 0; ch < 16; ch++) if (ch != 9) s.silence(ch);
	}
}

static std::vector<int> list(const char *a) {
	std::vector<int> v;
	std::stringstream ss(a);
	for (std::string x; std::getline(ss, x, ',');) v.push_back(atoi(x.c_str()));
	return v;
}

int main(int argc, char **argv) {
	if (argc < 7) { fprintf(stderr, "usage: %s <dir> <patch> <vels> <keys> <index> <out.raw>\n", argv[0]); return 2; }
	if (const char *on = getenv("JONES_FIT_ON")) kOn = kSampleRate / 1000 * atoi(on);
	ResourceManager rm;
	if (!rm.open(argv[1])) { fprintf(stderr, "%s\n", rm.error().c_str()); return 1; }
	const int patch = atoi(argv[2]), index = atoi(argv[5]);
	const std::vector<int> vels = list(argv[3]), keys = list(argv[4]);
	SoundSystem sys(rm);
	if (const char *fs = getenv("JONES_FIT_SECS")) fitSecs = atoi(fs);
	if (const char *fk = getenv("JONES_FIT_KEYS"); fk && *fk) {
		fitKeys.assign(128, false);
		for (int k : list(fk)) if (k >= 0 && k < 128) fitKeys[k] = true;
	}
	if (const char *lg = getenv("JONES_FIT_LOG")) loadParts(lg, patch);
	auto playAll = [&](Synth &s, std::vector<int16_t> &o) { if (parts.empty()) play(s, patch, keys, vels, o); else playParts(s, patch, o); };
	std::vector<int16_t> out;
	if (auto mt = sys.makeOutput("mt32")) playAll(*mt, out);
	const size_t seg = parts.empty() ? (size_t)vels.size() * keys.size() * (kOn + kOff) : parts.size() * (size_t)fitSecs * kSampleRate;
	out.resize(seg, 0);
	// JONES_FIT_WAVE=<wave>: the candidates are tone shapings of that stand-in wave instead ("db0 .. db7" lines).
	if (const char *fw = getenv("JONES_FIT_WAVE")) {
		const std::string tmp = std::string(argv[6]) + ".eq";
		for (std::string line; std::getline(std::cin, line);) {
			if (line.empty()) continue;
			FILE *e = fopen(tmp.c_str(), "w");
			fprintf(e, "%s %s\n", fw, line.c_str());
			fclose(e);
			setenv("JONES_WAVE_EQ", tmp.c_str(), 1);
			auto la = sys.makeNoRomMt32(sys.standInWaves());
			playAll(*la, out);
		}
		FILE *f = fopen(argv[6], "wb");
		fwrite(out.data(), 2, out.size(), f);
		fclose(f);
		printf("segment %zu\n", seg);
		return 0;
	}
	std::vector<Mt32Wave> waves = sys.standInWaves();
	for (std::string line; std::getline(std::cin, line);) {
		if (line.size() < 492) continue;
		Mt32Timbre t{index, std::vector<uint8_t>(246)};
		for (int i = 0; i < 246; i++) t.data[i] = (uint8_t)strtol(line.substr(2 * i, 2).c_str(), nullptr, 16);
		auto la = sys.makeNoRomMt32(waves, {t});
		playAll(*la, out);
	}
	FILE *f = fopen(argv[6], "wb");
	fwrite(out.data(), 2, out.size(), f);
	fclose(f);
	printf("segment %zu\n", seg);
}
