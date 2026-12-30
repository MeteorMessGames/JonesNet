#include "audio.h"
#include "log.h"
#include "opl2.h"
#include "square_synth.h"
#include "adlib_synth.h"
#include "mt32_synth.h"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <cstdio>
#include <cstdlib>
#include <deque>
#include <fstream>
#include <sstream>
#include <iterator>

#define TSF_IMPLEMENTATION
#include "../third_party/tsf.h"
#include "../third_party/mt32emu/mt32emu.h"
#include "../third_party/mt32emu/BReverbModel.h"
#include <array>

namespace jones {
namespace {

// MT-32 preset number (0-127) -> General MIDI program. The MT-32 factory timbre list follows the
// same family order as GM, so this is an approximation by instrument name.
const uint8_t kMt32ToGm[128] = {
	0, 1, 2, 4, 5, 4, 5, 3, 16, 17, 18, 16, 19, 19, 20, 21,
	6, 6, 6, 7, 7, 7, 8, 8, 62, 63, 62, 63, 38, 39, 38, 39,
	88, 89, 52, 98, 97, 99, 94, 85, 14, 96, 68, 86, 100, 78, 98, 80,
	48, 48, 49, 45, 40, 40, 42, 42, 43, 46, 46, 24, 25, 26, 27, 104,
	32, 32, 33, 34, 36, 37, 35, 35, 73, 73, 72, 72, 74, 75, 64, 65,
	66, 67, 71, 71, 68, 69, 70, 22, 56, 56, 57, 57, 60, 60, 58, 61,
	61, 11, 11, 12, 112, 9, 14, 13, 12, 107, 111, 78, 78, 76, 121, 47,
	117, 118, 118, 118, 116, 116, 119, 115, 112, 55, 124, 123, 127, 98, 87, 0};

// The game's own MT-32 setup (resource patch.001): which MT-32 timbre each program number selects,
// the custom timbres the game uploads, and the rhythm key map.
} // namespace

// GM instrument, octave and level per MT-32 patch of the game's patch.001, chosen by tools/timbrematch.cpp and then
// on the songs themselves to sound closest to the MT-32 through Munt (FluidR3; 2026-12-26: 6.57 -> 5.38 dB from Munt
// over 13 songs). Used only where the patch still names the timbre it was measured with (group, number).
struct GmTuned { uint8_t patch, group, number; int8_t prog, shift; float gain; };
static const GmTuned kGmTuned[] = {
	{5, 2, 2, 62, 0, 0.87f},
	{6, 2, 15, 47, 0, 1.03f},
	{7, 0, 27, 63, 0, 2.04f},
	{8, 0, 3, 32, 0, 1.05f},
	{9, 1, 23, 81, 0, 0.45f},
	{10, 0, 44, 63, 0, 1.43f},
	{11, 1, 40, 11, 0, 0.53f},
	{12, 1, 48, 107, 0, 0.81f},
	{13, 1, 24, 41, 0, 1.19f},
	{15, 1, 59, 124, -12, 1.19f},
	{17, 0, 27, 63, 0, 2.07f},
	{18, 0, 52, 50, 0, 0.48f},
	{19, 0, 54, 48, 0, 1.41f},
	{21, 0, 51, 45, 0, 0.38f},
	{32, 2, 15, 47, 0, 0.88f},
	{34, 2, 13, 122, 0, 1.61f},
	{35, 2, 12, 118, 0, 1.15f},
	{36, 2, 11, 105, 0, 0.25f},
	{37, 2, 10, 47, -12, 4.00f},
	{38, 2, 9, 86, 0, 1.29f},
	{39, 2, 8, 105, 12, 1.11f},
	{40, 2, 7, 37, 12, 0.25f},
	{41, 2, 6, 105, 12, 1.73f},
	{42, 2, 5, 127, 12, 0.39f},
	{46, 2, 1, 18, 0, 1.43f},
	{47, 2, 0, 113, -12, 1.79f},
};

// Stand-ins for the MT-32 PCM waves the game's own timbres use, when there are no ROM files: the soundfont sample
// for bank/preset/key that, inside the timbre through Munt, comes closest to the module (tools/wavematch.cpp), cut to
// the wave's length and set to its loop, loudness and pitch as measured on the module (numbers only; no ROM data).
static const Mt32WaveSpec kMt32StandIns[] = {
#include "mt32_standins.inc"
};

// Timbres of our own for the module's built-in timbres the game's music uses, when there are no ROM files: synth
// partials whose settings an optimiser chose to sound closest to each built-in timbre through Munt
// (tools/timbrefit.cpp). Index 0-63 group A, 64-127 group B; 246 bytes as hex.
struct FittedTimbre { int index; const char *hex; };
static const FittedTimbre kMt32Fitted[] = {
#include "mt32_fitted.inc"
};

static std::vector<Mt32Timbre> fittedTimbres() {
	std::vector<Mt32Timbre> v;
	// Testing: JONES_FITTED=<file> of "index hex" lines instead of the built-in list.
	static std::vector<std::string> fileHex;
	static std::vector<FittedTimbre> fromFile;
	if (const char *path = getenv("JONES_FITTED"); path && fromFile.empty()) {
		std::ifstream in(path);
		int index; std::string hex;
		while (in >> index >> hex) fileHex.push_back(hex), fromFile.push_back({index, nullptr});
		for (size_t i = 0; i < fromFile.size(); i++) fromFile[i].hex = fileHex[i].c_str();
		fromFile.push_back({-1, nullptr});
	}
	for (const FittedTimbre &f : fromFile.empty() ? std::vector<FittedTimbre>(std::begin(kMt32Fitted), std::end(kMt32Fitted)) : fromFile) {
		if (!f.hex || strlen(f.hex) != 492) continue;
		Mt32Timbre t{f.index, std::vector<uint8_t>(246)};
		for (int i = 0; i < 246; i++) { char b[3] = {f.hex[2 * i], f.hex[2 * i + 1], 0}; t.data[i] = (uint8_t)strtol(b, nullptr, 16); }
		v.push_back(std::move(t));
	}
	return v;
}

struct PatchBank {
	struct Entry { int group = 0, number = 0, keyShift = 24, bender = 12; };
	Entry patch[128];
	std::string timbreName[64];
	int rhythmTimbre[128];          // by MIDI key; 127 = unused
	bool loaded = false;
	// The GM instrument, octave and level that sound closest to each MT-32 patch, measured against Munt
	// (tools/timbrematch.cpp); prog -1 = not measured, the name-based choice below.
	struct Tune { int prog = -1, shift = 0; float gain = 1.0f; };
	Tune tune[128];

	PatchBank() { for (int &t : rhythmTimbre) t = 127; }

	void load(const std::vector<uint8_t> &d) {
		if (d.size() < 107 + 384 + 1) return;
		size_t p = 107;
		auto readPatches = [&](int first, int count) {
			for (int i = 0; i < count && p + 8 <= d.size(); i++, p += 8) {
				Entry &e = patch[first + i];
				e.group = d[p]; e.number = d[p + 1]; e.keyShift = d[p + 2]; e.bender = d[p + 4];
			}
		};
		readPatches(0, 48);
		int n = d[p++];
		for (int i = 0; i < n && i < 64 && p + 246 <= d.size(); i++, p += 246)
			timbreName[i] = std::string((const char *)&d[p], 10);
		if (p + 2 + 384 <= d.size() && d[p] == 0xab && d[p + 1] == 0xcd) {
			p += 2;
			readPatches(48, 48);
			if (p + 2 + 256 <= d.size() && d[p] == 0xdc && d[p + 1] == 0xba) {
				p += 2;
				for (int k = 0; k < 64; k++) rhythmTimbre[24 + k] = d[p + 4 * k];
			}
		}
		// Not by default: picked by spectral closeness alone, several are the wrong instrument to the ear (a vibraphone,
		// saw lead or telephone bell ringing on as a beep where the module plays a short note). JONES_GM_TUNED=1: test.
		if (getenv("JONES_GM_TUNED"))
			for (const GmTuned &t : kGmTuned)
				if (patch[t.patch].group == t.group && patch[t.patch].number == t.number) tune[t.patch] = {t.prog, t.shift, t.gain};
		loaded = true;
	}

	static bool has(const std::string &n, const char *w) { return n.find(w) != std::string::npos; }

	// GM program for a timbre the MT-32 ROM or the game's own timbre memory provides.
	int gmProgram(const Entry &e) const {
		if (e.group == 0 || e.group == 1) return kMt32ToGm[(e.group * 64 + e.number) & 127];
		if (e.group == 3) { static const int rh[] = {117, 118, 119, 115, 116}; return rh[e.number % 5]; }
		const std::string &n = timbreName[e.number & 63];
		if (has(n, "Elec Gtr")) return 27;
		if (has(n, "B-3by")) return 16;
		if (has(n, "SlapBass")) return 36;
		if (has(n, "Toms")) return 117;
		if (has(n, "Crash")) return 119;
		if (has(n, "Bel")) return 112;   // (Bell, TimeClkBel)
		if (has(n, "Blip")) return 80;
		if (has(n, "Jackhammer") || has(n, "Hydrolic") || has(n, "JonesDrm")) return 118;
		if (has(n, "Anvil")) return 113;
		if (has(n, "Type") || has(n, "Time4")) return 115;
		return 98;
	}

	// GM drum key for MT-32 ROM rhythm timbre n (R01 = 0), or 0 past R30.
	static int romDrum(int n) {
		// R01 Acou BD, Acou SD, Acou Hi/Mid/Low Tom, Elec SD, Clsd HiHat, OpenHiHat1, Crash Cym, Ride Cym, Rim Shot,
		// Hand Clap, Cowbell, Mt HiConga, High/Low Conga, Hi/Low Timbale, High/Low Bongo, High/Low Agogo,
		// Tambourine, Claves, Maracas, Smba Whis L/S, Cabasa, Quijada, OpenHiHat2 (R30)
		static const uint8_t rom[30] = {35, 38, 50, 47, 43, 40, 42, 46, 49, 51, 37, 39, 56, 62, 63, 64, 65, 66, 60, 61,
		                                67, 68, 54, 75, 70, 72, 71, 69, 58, 44};
		return n >= 0 && n < 30 ? rom[n] : 0;
	}

	// A melodic part whose patch is really a drum (an MT-32 ROM rhythm timbre, or one of the game's drum timbres):
	// the GM drum key to play its notes on, -1 for the game's toms (pitched: the key picks the tom), 0 = not a drum.
	// The original moves channel 9 of most tunes onto a melodic part and picks its kick and snare this way (17dd4da).
	int drumPatch(const Entry &e) const {
		if (e.group == 3) return romDrum(e.number);
		if (e.group != 2) return 0;
		const std::string &n = timbreName[e.number & 63];
		if (has(n, "JonesDrm")) return 38;
		if (has(n, "Toms")) return -1;
		if (has(n, "Crash")) return 49;
		return 0;
	}

	// General MIDI percussion key for a key on the MT-32 rhythm channel (0 = silent).
	int drumKey(int key) const {
		// The MT-32 rhythm setup's timbre number: 0-63 are the timbres in its memory (the game's own, timbreName),
		// 64-126 its ROM rhythm timbres R01... (2026-12-26: these two ranges were the wrong way round, so the kick played a
		// triangle, the snare and hi-hats claves). The game puts every ROM drum on the key GM has for that drum.
		int t = rhythmTimbre[key & 127];
		if (t == 127) return 0;
		if (t >= 64) { int k = romDrum(t - 64); return k ? k : std::max(35, std::min(81, key & 127)); }
		const std::string &n = timbreName[t & 63];
		if (has(n, "Anvil")) return 56;
		if (has(n, "Blip") || has(n, "Bell")) return 81;
		if (has(n, "Type")) return 37;
		if (has(n, "Hydrolic")) return 82;
		if (has(n, "Jackhammer") || has(n, "JonesDrm") || has(n, "Toms")) return 38;
		if (has(n, "Crash")) return 49;
		if (has(n, "Grinder") || has(n, "GratSweep")) return 70;
		if (has(n, "Time4")) return 76;
		return 75;
	}
};

namespace {

// Drives a soundfont (GM) with TinySoundFont. With a patch bank, MT-32 program numbers go through the
// game's own patch table first.
class TsfSynth : public Synth {
public:
	TsfSynth(tsf *f, std::shared_ptr<PatchBank> bank) : _f(f), _bank(std::move(bank)) {
		tsf_set_output(_f, TSF_STEREO_INTERLEAVED, kSampleRate, -9.0f);
		tsf_set_max_voices(_f, 96);
	}
	~TsfSynth() override { tsf_close(_f); }
	void program(int ch, int prog) override {
		if ((ch & 15) == 9 && _bank && _bank->loaded) { drumKit(ch); return; }   // the MT-32's rhythm part ignores program changes
		int gm = prog & 127;
		int shift = 0;
		float gain = 1.0f;
		if ((int)_drumAs.size() <= ch) { _drumAs.resize(ch + 1, 0); _prog.resize(ch + 1, -1); }
		_drumAs[ch] = 0;
		_prog[ch] = prog & 127;
		if (_bank && _bank->loaded) {
			const PatchBank::Entry &e = _bank->patch[prog & 127];
			const PatchBank::Tune &t = _bank->tune[prog & 127];
			_drumAs[ch] = _bank->drumPatch(e);
			gm = _bank->gmProgram(e);
			shift = e.keyShift - 24;
			if (t.prog >= 0 && !_drumAs[ch]) { gm = t.prog; shift += t.shift; gain = t.gain; }
			else if (mt32Drums && !_drumAs[ch]) gain = mt32Level(prog & 127);
			tsf_channel_set_pitchrange(_f, ch, (float)std::max(1, std::min(24, e.bender)));
		}
		if (ch >= 0 && ch < (int)_shift.size() + 4096) { if ((int)_shift.size() <= ch) _shift.resize(ch + 1, 0); _shift[ch] = shift; }
		if (ch >= 0) {
			if ((int)_gain.size() <= ch) { _gain.resize(ch + 1, 1.0f); _baseVol.resize(ch + 1, -1.0f); }
			if (_gain[ch] != gain) { _gain[ch] = gain; applyVolume(ch); }
		}
		tsf_channel_set_presetnumber(_f, ch, gm, (ch & 15) == 9);
	}
	void control(int ch, int cc, int val) override {
		tsf_channel_midi_control(_f, ch, cc, val);
		if (cc == 7 || cc == 11 || cc == 39 || cc == 43 || cc == 121) {   // the channel's volume: the patch's level on top
			if (ch >= 0 && ch < (int)_baseVol.size()) { _baseVol[ch] = tsf_channel_get_volume(_f, ch); applyVolume(ch); }
		}
	}
	void noteOn(int ch, int key, int vel) override {
		if (vel == 0) { noteOff(ch, key); return; }
		int dch = ch, k;
		if (drumAs(ch)) { dch = (ch & ~15) | 9; k = drumNote(ch, key); }
		else k = mapKey(ch, key);
		if ((dch & 15) == 9) { drumKit(dch); if (!k) return; }
		float level = drumLevel(dch, k);
		if (mt32Drums && (dch & 15) == 9) level *= mt32DrumTrim(drumAs(ch) && ch < (int)_prog.size() ? _prog[ch] : -1, k);
		tsf_channel_note_on(_f, dch, k, vel / 127.0f * level);
	}
	void noteOff(int ch, int key) override {
		if (drumAs(ch)) tsf_channel_note_off(_f, (ch & ~15) | 9, drumNote(ch, key));
		else tsf_channel_note_off(_f, ch, mapKey(ch, key));
	}
	void pitchBend(int ch, int v) override { tsf_channel_set_pitchwheel(_f, ch, v); }
	void silence(int ch) override { tsf_channel_sounds_off_all(_f, ch); }
	void render(int16_t *out, int frames) override { tsf_render_short(_f, out, frames, 1); }
private:
	// The standard GM kit on a drum channel, once (a channel TinySoundFont has not been told about plays the first
	// melodic preset). Program changes sent to the MT-32's rhythm part (which ignores them) selected a kit that does not
	// exist, with a patch's key shift on the drum keys.
	void drumKit(int ch) {
		if ((int)_kit.size() <= ch) _kit.resize(ch + 1, false);
		if (_kit[ch]) return;
		_kit[ch] = true;
		if ((int)_shift.size() > ch) _shift[ch] = 0;
		tsf_channel_set_presetnumber(_f, ch, 0, 1);
	}
	int drumAs(int ch) const { return (ch & 15) != 9 && ch < (int)_drumAs.size() ? _drumAs[ch] : 0; }
	int drumNote(int ch, int key) const {
		const int d = drumAs(ch);
		if (d > 0) return d;
		key += ch < (int)_shift.size() ? _shift[ch] : 0;   // the game's toms: low, low-mid, high-mid, high by pitch
		return key < 45 ? 41 : key < 50 ? 45 : key < 55 ? 48 : 50;
	}
	// The MT-32's hi-hats, tambourine and maracas are much softer next to its other drums than the soundfont's
	// (measured on the theme's rhythm part, Munt vs FluidR3: +9..15 dB); its kick and snare match.
	static float drumLevel(int ch, int key) {
		if ((ch & 15) != 9) return 1.0f;
		switch (key) {
		case 42: case 44: case 46: case 54: return 0.25f;   // about -12 dB
		case 70: return 0.18f;                             // about -15 dB
		default: return 1.0f;
		}
	}
public:
	// Beside Munt in the no-ROM MT-32 (HybridSynth, whose filter takes some of the cymbals' brightness): each drum the
	// game uses at the MT-32's level for it, measured note by note against Munt with the ROMs (tools/noteplay).
	bool mt32Drums = false;   // standing in for the MT-32 (no ROM files): its drum and instrument levels
	// Level per patch for the game's own GM choices, matched to the module's mix over the test songs (loudness only:
	// the instruments stay the game's). Testing: JONES_GM_LEVELS="patch:gain,...".
	static float mt32Level(int patch) {
		static float lv[128];
		static bool init = false;
		if (!init) {
			for (float &v : lv) v = 1.0f;
			static const struct { uint8_t p; float g; } kLevel[] = {
#include "mt32_gmlevels.inc"
			};
			for (const auto &k : kLevel) lv[k.p] = k.g;
			if (const char *q = getenv("JONES_GM_LEVELS"))
				for (int pa, n; *q;) {
					float g; n = 0;
					if (sscanf(q, "%d:%f%n", &pa, &g, &n) == 2 && pa >= 0 && pa < 128) lv[pa] = g;
					q += n ? n : 1;
					if (*q == ',') q++;
				}
			init = true;
		}
		return lv[patch & 127];
	}
	static float mt32DrumTrim(int patch, int key) {
		switch (patch) {
		case -1:   // the rhythm part, by GM key
			switch (key) {
			case 42: return 2.69f; case 44: case 46: return 4.0f; case 54: return 2.0f; case 70: return 2.11f;
			default: return 1.0f;
			}
		case 1: return 1.41f;
		case 2: return 2.5f;
		case 16: return 1.58f;
		case 20: return 0.68f;
		default: return 1.0f;
		}
	}
private:
	std::vector<bool> _kit;
	std::vector<int> _drumAs, _prog;
	std::vector<float> _gain;      // the patch's measured level (PatchBank::Tune), on the channel volume
	std::vector<float> _baseVol;   // the channel volume the game set (-1: TinySoundFont's default, not read yet)
	void applyVolume(int ch) {
		if (_baseVol[ch] < 0) _baseVol[ch] = tsf_channel_get_volume(_f, ch);
		tsf_channel_set_volume(_f, ch, _baseVol[ch] * _gain[ch]);
	}
	int mapKey(int ch, int key) const {
		if (_bank && _bank->loaded) {
			if ((ch & 15) == 9) { int k = _bank->drumKey(key); return k ? k : 0; }
			if (ch < (int)_shift.size()) key += _shift[ch];
		}
		return std::max(0, std::min(127, key));
	}
	tsf *_f;
	std::shared_ptr<PatchBank> _bank;
	std::vector<int> _shift;
};

// The soundfont for most patches, and the MT-32's own synthesis (Munt) for the patches in `la`: the game's timbres
// that Munt can play as the module does. A channel plays on whichever its current patch belongs to.
class HybridSynth : public Synth {
public:
	HybridSynth(std::unique_ptr<Synth> gm, std::unique_ptr<Synth> la, std::vector<bool> laPatch, float laGain)
	    : _gm(std::move(gm)), _la(std::move(la)), _laPatch(std::move(laPatch)), _laGain(laGain) { _la->masterVolume(15); }
	void program(int ch, int prog) override {
		const bool l = prog >= 0 && prog < (int)_laPatch.size() && _laPatch[prog];
		if ((int)_onLa.size() <= ch) _onLa.resize(ch + 1, false);
		if (_onLa[ch] != l) (l ? _gm : _la)->silence(ch);
		_onLa[ch] = l;
		if (_gmDry && !l) {   // the soundfont side: through the reverb or not, as the patch's reverb switch says
			if ((ch & 15) == 9) { _gmDry->program(ch, prog); _gm->program(ch, prog); return; }
			const bool dry = _la->reverbSwitch(prog & 127, 0) == 0;
			if ((int)_dry.size() <= ch) _dry.resize(ch + 1, false);
			if (_dry[ch] != dry) (dry ? _gm : _gmDry)->silence(ch);
			_dry[ch] = dry;
			(dry ? _gmDry : _gm)->program(ch, prog);
			return;
		}
		(l ? _la : _gm)->program(ch, prog);
	}
	// A second soundfont synth for the patches and rhythm keys whose reverb switch is off (with gmReverb).
	void setDry(std::unique_ptr<Synth> d) {
		_gmDry = std::move(d);
		for (int k = 0; k < 128; k++) _dryKey[k] = _la->reverbSwitch(-1, k) == 0;
	}
	void control(int ch, int cc, int val) override { _gm->control(ch, cc, val); _la->control(ch, cc, val); if (_gmDry) _gmDry->control(ch, cc, val); }
	bool rhythmOnLa = false;   // testing (JONES_LA_RHYTHM): the rhythm part through Munt too
	std::vector<bool> rhythmKeyLa;   // rhythm keys played through Munt (our own rhythm timbres)
	void noteOn(int ch, int key, int vel) override { at(ch, key).noteOn(ch, key, vel); }
	void noteOff(int ch, int key) override { at(ch, key).noteOff(ch, key); }
	void pitchBend(int ch, int v) override { _gm->pitchBend(ch, v); _la->pitchBend(ch, v); if (_gmDry) _gmDry->pitchBend(ch, v); }
	void silence(int ch) override { _gm->silence(ch); _la->silence(ch); if (_gmDry) _gmDry->silence(ch); }
	void render(int16_t *out, int frames) override {
		_gmBuf.assign((size_t)frames * 2, 0);
		_gm->render(_gmBuf.data(), frames);
		_buf.assign((size_t)frames * 2, 0);
		_la->render(_buf.data(), frames);
		_gmF.resize((size_t)frames * 2);
		for (int i = 0; i < frames * 2; i++) {
			float g = _gmBuf[i];
			for (Biquad &b : _eq[i & 1]) g = b.run(g);
			_gmF[i] = g;
		}
		if (gmReverb && frames > 0) addReverb(frames);
		if (_gmDry) {
			_gmBuf.assign((size_t)frames * 2, 0);
			_gmDry->render(_gmBuf.data(), frames);
			for (int i = 0; i < frames * 2; i++) {
				float g = _gmBuf[i];
				for (Biquad &b : _eqDry[i & 1]) g = b.run(g);
				_gmF[i] += g;
			}
		}
		for (int i = 0; i < frames * 2; i++)
			out[i] = (int16_t)std::max(-32768, std::min(32767, (int)std::lround(out[i] + _gmF[i] + _buf[i] * _laGain)));
	}
	// The soundfont side through the module's own reverb, as every MT-32 part is (Munt's model, at the module's
	// 32 kHz, with the mode, time and level the game set on the module).
	bool gmReverb = false;
	void addReverb(int frames) {
		int mode, time, level; bool mt32;
		if (!_la->reverbState(mode, time, level, mt32)) return;
		if (!_rv || mode != _rvMode || mt32 != _rvMt32) {
			_rv.reset(MT32Emu::BReverbModel::createBReverbModel((MT32Emu::ReverbMode)mode, mt32, MT32Emu::RendererType_BIT16S));
			_rv->open(); _rvMode = mode; _rvMt32 = mt32; _rvTime = -1;
		}
		if (time != _rvTime || level != _rvLevel) { _rv->setParameters((MT32Emu::Bit8u)time, (MT32Emu::Bit8u)level); _rvTime = time; _rvLevel = level; }
		// 44.1 kHz -> 32 kHz (linear: the soundfont side is already low-passed at 10 kHz)
		constexpr double down = kSampleRate / 32000.0;
		_inL.clear(); _inR.clear();
		for (; _dPos < frames - 1; _dPos += down) {
			const int i = (int)std::floor(_dPos); const float f = (float)(_dPos - i);
			const float aL = i < 0 ? _dPrev[0] : _gmF[i * 2], bL = _gmF[(i + 1) * 2];
			const float aR = i < 0 ? _dPrev[1] : _gmF[i * 2 + 1], bR = _gmF[(i + 1) * 2 + 1];
			_inL.push_back((MT32Emu::Bit16s)std::max(-32768.f, std::min(32767.f, aL + (bL - aL) * f)));
			_inR.push_back((MT32Emu::Bit16s)std::max(-32768.f, std::min(32767.f, aR + (bR - aR) * f)));
		}
		_dPos -= frames; _dPrev[0] = _gmF[(frames - 1) * 2]; _dPrev[1] = _gmF[(frames - 1) * 2 + 1];
		const size_t n = _inL.size();
		_wL.resize(n); _wR.resize(n);
		if (n) _rv->process(_inL.data(), _inR.data(), _wL.data(), _wR.data(), (MT32Emu::Bit32u)n);
		// 32 kHz -> 44.1 kHz into a queue that holds a few samples of delay
		constexpr double up = 32000.0 / kSampleRate;
		for (size_t j = 0; j < n; j++) {
			for (; _uPos < 1.0; _uPos += up)
				_wet.push_back({_uPrev[0] + (_wL[j] - _uPrev[0]) * (float)_uPos, _uPrev[1] + (_wR[j] - _uPrev[1]) * (float)_uPos});
			_uPos -= 1.0; _uPrev[0] = _wL[j]; _uPrev[1] = _wR[j];
		}
		if (!_wetPrimed) { for (int k = 0; k < 8; k++) _wet.push_front({0, 0}); _wetPrimed = true; }
		for (int i = 0; i < frames && !_wet.empty(); i++) {
			_gmF[i * 2] += _wet.front()[0]; _gmF[i * 2 + 1] += _wet.front()[1]; _wet.pop_front();
		}
	}
	// The soundfont side through filters like the MT-32's output stage (which Munt applies to its own side).
	struct Biquad {
		float b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0, z1 = 0, z2 = 0;
		float run(float x) { float y = b0 * x + z1; z1 = b1 * x - a1 * y + z2; z2 = b2 * x - a2 * y; return y; }
		static Biquad lowPass(float hz, float q) {
			const float w = 2 * (float)M_PI * hz / kSampleRate, c = std::cos(w), a = std::sin(w) / (2 * q), n = 1 + a;
			Biquad b; b.b0 = (1 - c) / 2 / n; b.b1 = (1 - c) / n; b.b2 = b.b0; b.a1 = -2 * c / n; b.a2 = (1 - a) / n; return b;
		}
		static Biquad highShelf(float hz, float db) {
			const float A = std::pow(10.f, db / 40), w = 2 * (float)M_PI * hz / kSampleRate, c = std::cos(w), s = std::sin(w);
			const float al = s / 2 * std::sqrt(2.f), r = 2 * std::sqrt(A) * al, n = (A + 1) - (A - 1) * c + r;
			Biquad b;
			b.b0 = A * ((A + 1) + (A - 1) * c + r) / n; b.b1 = -2 * A * ((A - 1) + (A + 1) * c) / n;
			b.b2 = A * ((A + 1) + (A - 1) * c - r) / n; b.a1 = 2 * ((A - 1) - (A + 1) * c) / n; b.a2 = ((A + 1) - (A - 1) * c - r) / n;
			return b;
		}
	};
	void setEq(float shelfHz, float shelfDb, float lowPassHz) {
		for (auto &side : _eq) {
			side.clear();
			if (shelfDb != 0) side.push_back(Biquad::highShelf(shelfHz, shelfDb));
			if (lowPassHz > 0) side.push_back(Biquad::lowPass(lowPassHz, 0.707f));
		}
		for (int i = 0; i < 2; i++) _eqDry[i] = _eq[i];
	}
	void tick() override { _gm->tick(); _la->tick(); if (_gmDry) _gmDry->tick(); }
	void reverb(int v) override { _la->reverb(v); }
private:
	Synth &at(int ch, int key) {
		if ((ch & 15) == 9) return rhythmOnLa || (key >= 0 && key < (int)rhythmKeyLa.size() && rhythmKeyLa[key]) ? *_la
		                         : _gmDry && key >= 0 && key < 128 && _dryKey[key] ? *_gmDry : *_gm;
		if (ch < (int)_onLa.size() && _onLa[ch]) return *_la;
		return _gmDry && ch < (int)_dry.size() && _dry[ch] ? *_gmDry : *_gm;
	}
	std::unique_ptr<Synth> _gm, _la;
	std::vector<bool> _laPatch, _onLa;
	float _laGain;
	std::vector<int16_t> _buf, _gmBuf;
	std::vector<Biquad> _eq[2], _eqDry[2];
	std::unique_ptr<Synth> _gmDry;
	std::vector<bool> _dry;
	bool _dryKey[128] = {};
	std::vector<float> _gmF;
	std::unique_ptr<MT32Emu::BReverbModel> _rv;
	int _rvMode = -1, _rvTime = -1, _rvLevel = -1; bool _rvMt32 = false;
	double _dPos = -1, _uPos = 0;
	float _dPrev[2] = {}, _uPrev[2] = {};
	std::vector<MT32Emu::Bit16s> _inL, _inR, _wL, _wR;
	std::deque<std::array<float, 2>> _wet;
	bool _wetPrimed = false;
};

bool fileExists(const std::string &p) { return std::ifstream(p, std::ios::binary).good(); }

} // namespace

struct SoundSystem::Playing {
	int number = 0;
	std::shared_ptr<SoundRes> res;
	SongData song;
	size_t next = 0;
	uint32_t tick = 0;
	int slot = 0;
	bool playing = false, paused = false, infinite = false;
	int pauses = 0;   // counted pauses (see pause)
	int loopsLeft = 1;
	int vol = 127;
	int signal = 0, dataInc = 0;
	int fadeTarget = -1, fadeStep = 0, fadeEvery = 1, fadeCount = 0;
	bool fadeStop = false;
	uint32_t elapsed = 0;
	bool effect = false;
	uint32_t started = 0;      // order of play() calls: newer sounds get hardware voices first
	struct ChanVoices { int channel, voices, priority; };
	std::vector<ChanVoices> voices;   // from the channel headers of the track in use
	int priority = 0;          // the Sound object's priority: the play list runs highest first
	bool bed = false;          // started with playBed: every channel keeps its own number (don't remap)
	// The track's channel entries in order, for the channel mapping (header flags and byte 2 as the interpreter keeps
	// them: the first entry of a channel gives its voices and priority, the flags of every entry count).
	std::vector<int> order;
	int chVoices[16] = {0}, chPrio[16] = {0};
	int fVoices[16] = {0}, fPrio[16] = {0};   // the floppy interpreter's: 1 voice, priority 0, then each entry's non-zero values
	bool chSet[16] = {false}, dontMap[16] = {false}, dontRemap[16] = {false}, muted[16] = {false};
	bool on[16] = {true, true, true, true, true, true, true, true, true, true, true, true, true, true, true, true};   // has a device channel (else silent)
	int chanVol[16] = {100, 100, 100, 100, 100, 100, 100, 100, 100, 100, 100, 100, 100, 100, 100, 100};   // last controller 7 per channel
};

SoundSystem::SoundSystem(const ResourceManager &rm) : _rm(rm) {
	_devices = {
		{"sb", "AdLib / Sound Blaster FM (OPL2)", DeviceKind::Music, 0x00, false, "OPL2 FM synthesis; AdLib and Sound Blaster FM are the same chip"},
		{"mt32", "Roland MT-32", DeviceKind::Music, 0x0c, true, "emulated with Munt when the MT-32 ROM files are present; otherwise the game's own MT-32 timbres through Munt's synthesis with stand-in samples from the soundfont, and the module's built-in ones mapped onto General MIDI"},
		{"gm", "General MIDI (soundfont)", DeviceKind::Music, 0x0c, true, "General MIDI soundfont synthesizer"},
		{"pas", "Pro Audio Spectrum (stereo FM)", DeviceKind::Music, 0x00, false, "two OPL2 chips, left and right, with the channels' pan split between them as Sierra's proaudio.drv does"},
		{"cms", "Creative Music System / Game Blaster", DeviceKind::Music, 0x09, false, "two SAA1099 chips, 12 voices, stereo, as Sierra's cms.drv plays them"},
		{"tandy", "Tandy 3-voice", DeviceKind::Music, 0x13, false, "SN76496, 3 tone voices, as Sierra's tandy3v.drv plays them"},
		{"ps1", "IBM PS/1", DeviceKind::Music, 0x13, false, "the Tandy chip and driver logic, with ibmps1.drv's own volume curve (quieter, gentler fades)"},
		{"speaker", "PC speaker", DeviceKind::Music, 0x12, false, "one square-wave voice, as Sierra's std.drv plays it"},
		{"dac-sb", "Sound Blaster digital audio", DeviceKind::Speech, -1, false, "speech and digital effects"},
		{"dac-tandy", "Tandy / IBM PS/1 digital audio", DeviceKind::Speech, -1, false, "speech through the 6-bit 7 kHz DAC both machines used"},
		{"dac-disney", "Disney Sound Source", DeviceKind::Speech, -1, false, "speech, 7 kHz, 8-bit"},
		{"cdaudio", "CD audio tracks", DeviceKind::Speech, -1, false, "red-book audio (needs the original disc)"},
	};
	_bank = std::make_shared<PatchBank>();
	if (const ResEntry *e = _rm.find((uint8_t)ResType::Patch, 1)) {
		std::vector<uint8_t> d;
		if (_rm.read(*e, d)) _bank->load(d);
	}
	_sfPath = findSoundfont();
	selectMusic("mt32");
}

// When the game's clock drives the sequencer (setExternalClock), its ticks arrive in bursts on the game thread, and a
// message sent straight to the synth would only take effect at the start of the next audio buffer (23 ms): notes land
// early or late, and a short note whose on and off fall in one buffer never sounds. Each message is stamped instead
// with its tick and played at that tick's sample position, a fixed delay behind (as ScummVM schedules its MIDI). The
// sequencer itself still runs on the game's clock, so what the game observes (cues, signals) does not change.
class TimedSynth : public Synth {
public:
	explicit TimedSynth(std::unique_ptr<Synth> s) : _s(std::move(s)) {}
	bool timed = false;        // set while the game's clock drives the sequencer
	uint32_t tickNow = 0;      // the sequencer tick the calls being made belong to
	int64_t frameNow = 0;      // frames rendered so far
	void program(int ch, int prog) override { put([=](Synth &s) { s.program(ch, prog); }); }
	void control(int ch, int cc, int val) override { put([=](Synth &s) { s.control(ch, cc, val); }); }
	void noteOn(int ch, int key, int vel) override { put([=](Synth &s) { s.noteOn(ch, key, vel); }); }
	void noteOff(int ch, int key) override { put([=](Synth &s) { s.noteOff(ch, key); }); }
	void pitchBend(int ch, int v) override { put([=](Synth &s) { s.pitchBend(ch, v); }); }
	void silence(int ch) override { put([=](Synth &s) { s.silence(ch); }); }
	void routeChannel(int ch, int dev) override { put([=](Synth &s) { s.routeChannel(ch, dev); }); }
	void tick() override { put([](Synth &s) { s.tick(); }); }
	void reverb(int n) override { put([=](Synth &s) { s.reverb(n); }); }
	int hardwareVoices() const override { return _s->hardwareVoices(); }
	bool masterVolume(int v) override { flush(); return _s->masterVolume(v); }
	// Renders `frames`, playing each queued message at its own sample position.
	void render(int16_t *out, int frames) override {
		int done = 0;
		while (done < frames) {
			while (!_q.empty() && _q.front().first <= frameNow) { _q.front().second(*_s); _q.pop_front(); }
			int n = frames - done;
			if (!_q.empty()) n = (int)std::min<int64_t>(n, _q.front().first - frameNow);
			_s->render(out + done * 2, n);
			done += n; frameNow += n;
		}
	}
	void flush() { while (!_q.empty()) { _q.front().second(*_s); _q.pop_front(); } }
private:
	static constexpr int kPerTick = kSampleRate / 60, kDelay = 2048;
	void put(std::function<void(Synth &)> f) {
		if (!timed || getenv("JONES_UNTIMED")) { flush(); f(*_s); return; }   // JONES_UNTIMED: the old way, for comparison
		int64_t at = _anchorFrame + ((int64_t)tickNow - _anchorTick) * kPerTick;
		// (Re)anchor on the first message, after a pause or a jump of the game's clock (more than a second off).
		if (!_anchored || at < frameNow || at > frameNow + kDelay + kSampleRate) {
			if (_anchored && ++_resyncs % 20 == 1) LOGI("music timing: re-synced to the audio clock (%d times; message was %lld frames %s)", _resyncs, (long long)(at < frameNow ? frameNow - at : at - frameNow), at < frameNow ? "late" : "early");
			_anchored = true; _anchorTick = tickNow; _anchorFrame = frameNow + kDelay; at = _anchorFrame; _errAvg = 0;
		} else {
			// The game's clock and the sound card's drift apart slowly; pull the anchor a little toward keeping the
			// messages kDelay ahead, so the tempo bends by a fraction of a percent instead of skipping.
			// The error is averaged (the audio thread renders in whole buffers, so each reading jitters by one) and the
			// anchor moves at most 32 frames once per tick, only when the average is well off: notes keep the grid.
			_errAvg += ((double)(at - (frameNow + kDelay)) - _errAvg) / 64.0;
			if (tickNow != _lastAdjustTick) {
				_lastAdjustTick = tickNow;
				// Inside +-1536 frames (35 ms) nothing moves, so notes keep the exact grid; past it the anchor walks back.
				int64_t step = _errAvg > 1536 ? 32 : _errAvg < -1536 ? -32 : 0;
				_anchorFrame -= step; _errAvg -= (double)step; at -= step;
			}
		}
		if (!_q.empty() && at < _q.back().first) at = _q.back().first;   // keep the order the sequencer gave
		_q.emplace_back(at, std::move(f));
	}
	std::unique_ptr<Synth> _s;
	std::deque<std::pair<int64_t, std::function<void(Synth &)>>> _q;
	bool _anchored = false;
	int _resyncs = 0;
	double _errAvg = 0;
	uint32_t _lastAdjustTick = 0;
	int64_t _anchorTick = 0, _anchorFrame = 0;
};

SoundSystem::~SoundSystem() { _timed = nullptr; _synth.reset(); if (_sfBase) tsf_close((tsf *)_sfBase); }

bool SoundSystem::implemented(const std::string &key) const {
	if (speechImplemented(key)) return true;
	if (key == "speaker" || key == "adlib" || key == "sb" || key == "cms" || key == "tandy" || key == "ps1" || key == "pas") return true;
	if (key == "mt32" && !findMt32Roms(mt32RomDirs()).control.empty()) return true;
	if (key == "mt32" || key == "gm") return !findSoundfont().empty();
	return false;
}

std::string SoundSystem::findSoundfont() const {
	std::vector<std::string> c;
	if (!_sfPath.empty()) c.push_back(_sfPath);
	if (const char *e = getenv("JONES_SF2")) c.push_back(e);
	c.insert(c.end(), {"FluidR3_GM.sf2", "soundfont.sf2", "../FluidR3_GM.sf2", "/usr/share/sounds/sf2/FluidR3_GM.sf2",
	                   "/usr/share/soundfonts/FluidR3_GM.sf2", "/usr/share/sounds/sf2/default-GM.sf2", "/usr/share/sounds/sf2/TimGM6mb.sf2"});
	for (auto &p : c) if (fileExists(p)) return p;
	return "";
}

// Where MT-32 ROM files may be: JONES_MT32_ROMS, beside the program, a roms folder, the game's folder.
std::vector<std::string> SoundSystem::mt32RomDirs() const {
	std::vector<std::string> d;
	if (const char *e = getenv("JONES_MT32_ROMS")) d.push_back(e);
	d.insert(d.end(), {"", "roms", "mt32-roms", "mt32"});
	if (!_rm.dir().empty()) { d.push_back(_rm.dir()); d.push_back(_rm.dir() + "/roms"); d.push_back(_rm.dir() + "/.."); }
	return d;
}

void SoundSystem::setGmTune(int patch, int prog, int shift, float gain) {
	if (patch < 0 || patch > 127) return;
	_bank->tune[patch] = {prog, shift, gain};
}

// Resampling for the stand-in waves: 16-tap windowed sinc, lowpassed below the lower of the two rates. src(i) gives
// source sample i (the caller handles loops and ends).
template <class Src> static float sincAt(const Src &src, double pos, double cutoff) {
	const int taps = 8;
	const int i0 = (int)std::floor(pos);
	double sum = 0, wsum = 0;
	for (int k = i0 - taps + 1; k <= i0 + taps; k++) {
		const double x = pos - k;
		const double s = x == 0 ? 1 : std::sin(3.14159265358979 * x * cutoff) / (3.14159265358979 * x * cutoff);
		const double w = 0.5 + 0.5 * std::cos(3.14159265358979 * x / taps);
		sum += src(k) * s * w;
		wsum += s * w;
	}
	return (float)(wsum != 0 ? sum / wsum * 1.0 : 0);
}

bool SoundSystem::soundfontWave(const Mt32WaveSpec &s, Mt32Wave &w) {
	if (!_sfBase) {
		const std::string sf = findSoundfont();
		if (sf.empty() || !(_sfBase = tsf_load_filename(sf.c_str()))) return false;
		_sfBasePath = sf;
	}
	tsf *f = (tsf *)_sfBase;
	const int pi = tsf_get_presetindex(f, s.bank, s.preset);
	if (pi < 0) return false;
	const tsf_preset &pr = f->presets[pi];
	const tsf_region *r = nullptr;
	for (int i = 0; i < pr.regionNum && !r; i++)
		if (pr.regions[i].lokey <= s.key && s.key <= pr.regions[i].hikey && pr.regions[i].lovel <= 100 && 100 <= pr.regions[i].hivel) r = &pr.regions[i];
	if (!r || r->end <= r->offset + 64 || !r->sample_rate) return false;
	const float *S = f->fontSamples;
	const double sr = r->sample_rate, f0c = 440.0 * std::pow(2.0, (r->pitch_keycenter - r->transpose - r->tune / 100.0 - 69) / 12.0);
	const bool srcLoops = r->loop_end > r->loop_start + 16 && r->loop_end <= r->end;
	double f0n = f0c;   // the stand-in's pitch played at 32 kHz
	w.number = s.wave;
	w.loop = s.loop;
	w.samples.clear();
	if (s.loop) {   // the MT-32 loops the whole wave: one loop of the soundfont's sample, stretched to 2K << n samples
		if (!srcLoops) return false;
		const int len = (int)(r->loop_end - r->loop_start);
		const double l32 = len * 32000.0 / sr;
		const int reps = std::max(1, (int)std::ceil(2048 / l32));
		int exp = (int)std::lround(std::log2(l32 * reps / 2048));
		exp = std::max(0, std::min(3, exp));
		const int T = 2048 << exp;
		const double step = (double)len * reps / T;
		auto src = [&](int k) { k %= len; if (k < 0) k += len; return S[r->loop_start + k]; };
		for (int i = 0; i < T; i++) w.samples.push_back(sincAt(src, i * step, std::min(1.0, 1 / step)));
		f0n = f0c * ((double)len * reps / sr) / (T / 32000.0);
	} else {   // a one-shot as long as the MT-32's, the soundfont's loop played on if it is shorter
		const double step = sr / 32000.0;
		auto src = [&](int k) -> float {
			if (k < 0) return 0;
			long p = (long)r->offset + k;
			if (srcLoops && p >= (long)r->loop_end) p = r->loop_start + (p - r->loop_start) % (r->loop_end - r->loop_start);
			return p < (long)r->end ? S[p] : 0;
		};
		for (int i = 0; i < s.length; i++) w.samples.push_back(sincAt(src, i * step, std::min(1.0, 1 / step)));
		for (int i = 0; i < 64 && i < s.length; i++) w.samples[s.length - 1 - i] *= i / 64.0f;
	}
	double e = 0;
	for (float v : w.samples) e += (double)v * v;
	const double rms = std::sqrt(e / std::max<size_t>(1, w.samples.size()));
	if (rms < 1e-6) return false;
	for (float &v : w.samples) v = std::max(-0.99f, std::min(0.99f, (float)(v * s.rms / rms)));
	double pitch = s.f60 > 0 ? 20480 + 4096 * std::log2(s.f60 / f0n) : s.speedPitch - 4096 * std::log2(f0n / f0c);
	w.pitch = (int)std::max(0.0, std::min(65535.0, std::round(pitch)));
	return true;
}

// Our own tone shaping of a stand-in wave (fitted to how the game's patches sound through Munt with the ROMs, no Roland
// data): gains in dB at 100 Hz .. 12.8 kHz in octaves (of the wave's 32 kHz playback), then a gain curve in dB over
// the wave (at its start, 1/3, 2/3 and end), its loudness kept.
struct WaveEq { int wave; float db[8]; float env[4]; };
static const WaveEq kMt32WaveEq[] = {
#include "mt32_waveeq.inc"
	{-1, {}, {}},
};

static void eqWave(Mt32Wave &w, const float *db, const float *env) {
	struct Bq { double b0, b1, b2, a1, a2, z1 = 0, z2 = 0; double run(double x) { double y = b0 * x + z1; z1 = b1 * x - a1 * y + z2; z2 = b2 * x - a2 * y; return y; } };
	std::vector<Bq> bands;
	for (int i = 0; i < 8; i++) {
		if (db[i] == 0) continue;
		const double A = std::pow(10.0, db[i] / 40), w0 = 2 * M_PI * (100 << i) / 32000.0, al = std::sin(w0) / (2 * 1.0), c = std::cos(w0);
		const double n = 1 + al / A;
		bands.push_back({(1 + al * A) / n, -2 * c / n, (1 - al * A) / n, -2 * c / n, (1 - al / A) / n});
	}
	if (w.samples.empty()) return;
	double e0 = 0, e1 = 0;
	for (float v : w.samples) e0 += (double)v * v;
	auto pass = [&](bool keep) {
		for (float &v : w.samples) {
			double x = v;
			for (Bq &b : bands) x = b.run(x);
			if (keep) v = (float)x;
		}
	};
	if (!bands.empty()) {
		if (w.loop) pass(false);   // a looping wave: start from the filter's state at the loop's end, so the loop stays seamless
		pass(true);
	}
	if (!w.loop && (env[0] || env[1] || env[2] || env[3])) {   // a looping wave keeps its level (the loop must stay seamless)
		const size_t n = w.samples.size();
		for (size_t i = 0; i < n; i++) {
			const float x = 3.0f * i / std::max<size_t>(1, n - 1);
			const int j = std::min(2, (int)x);
			const float db = env[j] + (env[j + 1] - env[j]) * (x - j);
			w.samples[i] *= std::pow(10.0f, db / 20);
		}
	}
	for (float v : w.samples) e1 += (double)v * v;
	const float g = e1 > 0 ? (float)std::sqrt(e0 / e1) : 1.0f;
	for (float &v : w.samples) v = std::max(-0.99f, std::min(0.99f, v * g));
}

std::vector<Mt32Wave> SoundSystem::standInWaves() {
	std::vector<WaveEq> eq(std::begin(kMt32WaveEq), std::end(kMt32WaveEq));
	if (const char *path = getenv("JONES_WAVE_EQ")) {   // testing: "wave db0 .. db7" lines instead
		eq.clear();
		std::ifstream in(path);
		std::string line;
		while (std::getline(in, line)) {   // "wave db0 .. db7 [env0 .. env3]"
			WaveEq e{};
			std::istringstream ls(line);
			if (!(ls >> e.wave)) continue;
			for (float &d : e.db) ls >> d;
			for (float &d : e.env) if (!(ls >> d)) d = 0;
			eq.push_back(e);
		}
	}
	std::vector<Mt32Wave> waves;
	for (const Mt32WaveSpec &ws : kMt32StandIns) {
		Mt32Wave w;
		if (!soundfontWave(ws, w)) continue;
		for (const WaveEq &e : eq) if (e.wave == w.number) eqWave(w, e.db, e.env);
		waves.push_back(std::move(w));
	}
	return waves;
}

std::unique_ptr<Synth> SoundSystem::makeNoRomMt32(const std::vector<Mt32Wave> &waves, const std::vector<Mt32Timbre> &timbres) {
	std::vector<uint8_t> d;
	if (const ResEntry *e = _rm.find((uint8_t)ResType::Patch, 1)) _rm.read(*e, d);
	return makeMt32SynthNoRom(waves, timbres, d);
}

std::string SoundSystem::patchInfo(int patch) const {
	if (!_bank->loaded || patch < 0 || patch > 127) return "";
	const PatchBank::Entry &e = _bank->patch[patch];
	char b[128];
	snprintf(b, sizeof b, "group %d number %d keyshift %d gm %d drum %d timbre '%s'", e.group, e.number, e.keyShift - 24,
	         _bank->gmProgram(e), _bank->drumPatch(e), e.group == 2 ? _bank->timbreName[e.number & 63].c_str() : "");
	return b;
}

std::unique_ptr<Synth> SoundSystem::makeSynth(const std::string &key) {
	// The CD and floppy releases ship different revisions of the drivers; follow the music data's release.
	const bool cd = _rm.hasSet(0) || _rm.hasSet(1) ? _rm.policy().sound == 1 : _rm.layout() == "4/28";
	if (key == "speaker") return makeSpeakerSynth(cd);
	if (key == "cms" || key == "tandy" || key == "ps1") {   // the drivers take their envelopes from patch.101
		std::vector<uint8_t> d;
		if (const ResEntry *e = _rm.find((uint8_t)ResType::Patch, 101)) _rm.read(*e, d);
		return key == "cms" ? makeCmsSynth(d, cd) : makeTandySynth(d, key == "ps1", cd);
	}
	if (key == "adlib" || key == "sb" || key == "pas") {   // AdLib and Sound Blaster FM are the same chip; Pro Audio has two
		std::vector<uint8_t> d;
		if (const ResEntry *e = _rm.find((uint8_t)ResType::Patch, 3)) _rm.read(*e, d);
		if (d.size() < 1344) return nullptr;
		return makeAdlibSynth(d, cd, key == "pas");
	}
	if (key == "mt32") {   // the real module's sound, from the user's own ROM files
		_mt32Roms.clear();
		Mt32Roms roms = findMt32Roms(mt32RomDirs());
		if (!roms.control.empty()) {
			std::vector<uint8_t> d;
			if (const ResEntry *e = _rm.find((uint8_t)ResType::Patch, 1)) _rm.read(*e, d);
			if (auto s = makeMt32Synth(roms, d)) { _mt32Roms = roms.control; return s; }
		}
	}
	if (key == "mt32" || key == "gm") {
		std::string sf = findSoundfont();
		if (sf.empty()) return nullptr;
		// Load the 148 MB soundfont once; further synths share its sample data.
		if (!_sfBase || _sfBasePath != sf) {
			if (_sfBase) tsf_close((tsf *)_sfBase);
			_sfBase = tsf_load_filename(sf.c_str());
			_sfBasePath = sf;
		}
		if (!_sfBase) return nullptr;
		tsf *f = tsf_copy((tsf *)_sfBase);
		if (!f) return nullptr;
		_sfPath = sf;
		// MT-32 without ROM files: the game's own timbres (the patches naming one) through Munt's synthesis with stand-in
		// waves from the soundfont, the module's built-in timbres and the rhythm part on the soundfont as GM.
		// JONES_LA_PATCHES="5,46,..." picks the patches instead (testing), JONES_LA_PATCHES=none turns it off.
		if (key == "mt32" && _bank->loaded) {
			std::vector<bool> la(128, false), rhythmLa(128, false);
			const char *lp = getenv("JONES_LA_PATCHES");
			if (lp) {
				for (const char *q = lp; *q;) { char *e; long p = strtol(q, &e, 10); if (e == q) break; if (p >= 0 && p < 128) la[p] = true; q = *e ? e + 1 : e; }
			} else {
				std::vector<bool> fitted(256, false);
				for (const Mt32Timbre &t : fittedTimbres()) fitted[t.index & 255] = true;
				for (int p = 0; p < 128; p++) {
					const PatchBank::Entry &e = _bank->patch[p];
					// The game's own timbres, but not its drums: their stand-in waves are pitched samples, a tone on a drum.
					la[p] = (e.group == 2 && !_bank->drumPatch(e)) || (e.group < 2 && fitted[(e.group * 64 + e.number) & 127]) ||
					        (e.group == 3 && e.number < 30 && fitted[128 + e.number]);
				}
			}
			{
				std::vector<bool> fitted(256, false);
				for (const Mt32Timbre &t : fittedTimbres()) fitted[t.index & 255] = true;
				for (int k = 0; k < 128; k++) {   // rhythm keys whose ROM rhythm timbre we have a timbre of our own for
					const int t = _bank->rhythmTimbre[k];
					rhythmLa[k] = t >= 64 && t < 64 + 30 && fitted[128 + t - 64];
				}
			}
			std::vector<Mt32Wave> waves = standInWaves();
			// Testing: JONES_LA_ROMS=<dir> uses Munt with those ROMs for the Munt side (to measure what the stand-ins cost).
			std::unique_ptr<Synth> m;
			if (const char *rd = getenv("JONES_LA_ROMS")) {
				std::vector<uint8_t> d;
				if (const ResEntry *e = _rm.find((uint8_t)ResType::Patch, 1)) _rm.read(*e, d);
				m = makeMt32Synth(findMt32Roms({rd}), d);
			} else if (std::find(la.begin(), la.end(), true) != la.end()) {
				m = makeNoRomMt32(waves, getenv("JONES_NO_FITTED") ? std::vector<Mt32Timbre>{} : fittedTimbres());
			}
			if (m) {
				auto gmSide = std::make_unique<TsfSynth>(f, _bank);
				gmSide->mt32Drums = getenv("JONES_NO_DRUMTRIM") == nullptr;
				auto h = std::make_unique<HybridSynth>(std::move(gmSide), std::move(m), la,
				                                       getenv("JONES_LA_GAIN") ? (float)atof(getenv("JONES_LA_GAIN")) : 1.0f);
				h->rhythmOnLa = getenv("JONES_LA_RHYTHM") != nullptr;
				// The module's reverb on the soundfont side too (testing: JONES_GM_REVERB=0 turns it off).
				h->gmReverb = getenv("JONES_GM_REVERB") ? atoi(getenv("JONES_GM_REVERB")) != 0 : true;
				if (h->gmReverb) {
					if (tsf *f2 = tsf_copy((tsf *)_sfBase)) {
						auto dry = std::make_unique<TsfSynth>(f2, _bank);
						dry->mt32Drums = getenv("JONES_NO_DRUMTRIM") == nullptr;
						h->setDry(std::move(dry));
					}
				}
				h->rhythmKeyLa = rhythmLa;
				{   // Matched to the MT-32's output over the test songs. Testing: JONES_GM_EQ="shelfHz:shelfDb:lowPassHz".
					float sh = 1200, sd = -3, lp = 10000;
					if (const char *q = getenv("JONES_GM_EQ")) sscanf(q, "%f:%f:%f", &sh, &sd, &lp);
					h->setEq(sh, sd, lp);
				}
				return h;
			}
		}
		return std::make_unique<TsfSynth>(f, _bank);
	}
	return nullptr;
}

int SoundSystem::reverb(int v) {
	std::lock_guard<std::mutex> lk(_mu);
	int old = _reverb;
	if (v >= 0 && v <= 10) { _reverb = v; if (_synth) _synth->reverb(v); }
	return old;
}

void SoundSystem::setExternalClock(bool on) {
	std::lock_guard<std::mutex> lk(_mu);
	_external = on;
	if (_timed) { if (!on) _timed->flush(); _timed->timed = on; _timed->tickNow = _vmTick; }
}

void SoundSystem::masterVolume(int v) {
	std::lock_guard<std::mutex> lk(_mu);
	_master = v < 0 ? 0 : v > 15 ? 15 : v;
	_synthMaster = _synth && _synth->masterVolume(_master);
}

int SoundSystem::polyphony() const {
	// std.drv 1, tandy3v.drv / ibmps1.drv 3, adl.drv / sndblast.drv / proaudio.drv 9, cms.drv 12, mt32.drv 32 (GM: as MT-32).
	if (_musicKey == "speaker") return 1;
	if (_musicKey == "tandy" || _musicKey == "ps1") return 3;
	if (_musicKey == "sb" || _musicKey == "pas") return 9;   // proaudio.drv too
	if (_musicKey == "cms") return 12;
	return 32;
}

std::string SoundSystem::selectMusic(const std::string &key0) {
	std::string key = key0 == "adlib" ? "sb" : key0;
	// Preference order when the requested output is not available yet.
	std::vector<std::string> order{key, "sb", "mt32", "gm", "speaker"};
	for (auto &k : order) {
		// Build the new synth (a 148 MB soundfont load can take many seconds) without holding the lock, so the audio
		// thread and the game keep running; only the swap and the catch-up below need it.
		std::unique_ptr<Synth> s = makeSynth(k);
		if (!s) continue;
		std::unique_ptr<Synth> old;
		std::lock_guard<std::mutex> lk(_mu);
		old = std::move(_synth);
		auto timed = std::make_unique<TimedSynth>(std::move(s));
		_timed = timed.get();
		_timed->timed = _external;
		_timed->tickNow = _vmTick;
		_synth = std::move(timed);
		_synthMaster = _synth && _synth->masterVolume(_master);
		_musicKey = k;
		_synth->reverb(_reverb);
		// Sounds that were playing carry on from the same moment on the new output: rebuild their
		// event list for the new device's track and replay the program/volume setup up to now.
		for (auto &p : _sounds) {
			if (!p) continue;
			uint32_t at = p->tick;
			buildSongFor(*p);
			p->next = 0;
			while (p->next < p->song.events.size() && p->song.events[p->next].tick < at) {
				const MidiEvent &e = p->song.events[p->next++];
				int t = e.status & 0xf0;
				if (p->playing && (t == 0xc0 || t == 0xb0)) dispatch(*p, e);
			}
			if (p->playing) for (int c = 0; c < 16; c++) { _synth->control(p->slot * 16 + c, 7, 100 * p->vol / 127); }
		}
		_voicesSent.clear();
		assignVoices();
		return k;
	}
	std::lock_guard<std::mutex> lk(_mu);
	_timed = nullptr;
	_synth.reset();
	_musicKey = "";
	return "";
}

std::shared_ptr<SoundRes> SoundSystem::load(int number) {
	auto it = _cache.find(number);
	if (it != _cache.end()) return it->second;
	const ResEntry *e = _rm.find((uint8_t)ResType::Sound, (uint16_t)number);
	std::vector<uint8_t> d;
	auto r = std::make_shared<SoundRes>();
	if (!e || !_rm.read(*e, d) || !r->parse(d)) return _cache[number] = nullptr;
	return _cache[number] = r;
}

void SoundSystem::buildSongFor(Playing &p) {
	// pick the track list for the selected device, else the MT-32 / first one
	int want = 0x0c;
	for (auto &d : _devices) if (d.key == _musicKey) want = d.trackDevice;
	p.song = SongData();
	p.voices.clear();
	if (!p.res) return;
	auto it = p.res->devices.find(want);
	if (it == p.res->devices.end()) it = p.res->devices.find(0x0c);
	if (it == p.res->devices.end()) it = p.res->devices.begin();
	p.song = buildSong(it->second);
	// Channel header byte 2: priority in the high nibble (higher first), voice count in the low one.
	for (const SoundChannel &c : it->second)
		if (c.number != 15 && (c.flags & 15)) p.voices.push_back({c.number, c.flags & 15, c.flags >> 4});
	std::stable_sort(p.voices.begin(), p.voices.end(), [](const Playing::ChanVoices &a, const Playing::ChanVoices &b) { return a.priority > b.priority; });
	p.order.clear();
	for (int c = 0; c < 16; c++) { p.chVoices[c] = p.chPrio[c] = 0; p.chSet[c] = p.dontMap[c] = p.dontRemap[c] = p.muted[c] = false; }
	for (int c = 0; c < 16; c++) { p.fVoices[c] = 1; p.fPrio[c] = 0; }
	for (const SoundChannel &c : it->second) {   // as the interpreter loads them (CD 2097:0713, floppy sciv256 2181:0797)
		if (c.digital) continue;
		if (c.flags & 15) p.fVoices[c.number] = c.flags & 15;
		if (c.flags >> 4) p.fPrio[c.number] = c.flags >> 4;
		p.order.push_back(c.number);
		if (c.hi & 1) { p.dontMap[c.number] = true; continue; }   // played on its own channel, outside the map
		if (c.hi & 2) p.dontRemap[c.number] = true;
		if (c.hi & 4) p.muted[c.number] = true;
		if (!p.chSet[c.number]) { p.chSet[c.number] = true; p.chVoices[c.number] = c.flags & 15; p.chPrio[c.number] = c.flags >> 4; }
	}
	p.song.loopTick = -1;
	for (auto &e : p.song.events) if (e.status == 0xcf && e.a == 0x7f && p.song.loopTick < 0) p.song.loopTick = e.tick;
}

int SoundSystem::effVol(const Playing &p) const { return p.vol * (p.effect ? _sfxGain : _musicGain) / 100; }

void SoundSystem::refreshVolumes() {
	std::lock_guard<std::mutex> lk(_mu);
	// A volume slider on a host screen moves in many steps while the synth is not rendered: sent at once, a step's
	// 16 controllers per sound piled up and overflowed the MT-32's MIDI queue on resume (the last levels and notes
	// were lost and the music stayed quiet). Paused, only the newest levels go, once, on resume.
	if (_hostPause > 0) { _volumesDirty = true; return; }
	sendVolumes();
}

void SoundSystem::sendVolumes() {
	_volumesDirty = false;
	if (!_synth) return;
	for (auto &sp : _sounds)
		if (sp && sp->playing)
			for (int c = 0; c < 16; c++) _synth->control(sp->slot * 16 + c, 7, sp->chanVol[c] * effVol(*sp) / 127);
}

int SoundSystem::init(int number, bool effect) {
	// Read and decode the sound resource without the lock: only the game thread touches the cache, and a slow disk
	// read must not stall the audio thread (that is what made the sound hang when a turn ended).
	auto p = std::make_unique<Playing>();
	p->number = number;
	p->effect = effect;
	p->res = load(number);
	std::lock_guard<std::mutex> lk(_mu);
	size_t h = 0;
	for (; h < _sounds.size(); h++) if (!_sounds[h]) break;
	if (h == _sounds.size()) _sounds.emplace_back();
	p->slot = (int)h;
	buildSongFor(*p);
	_sounds[h] = std::move(p);
	return (int)h + 1;
}

void SoundSystem::dispose(int handle) {
	std::lock_guard<std::mutex> lk(_mu);
	if (handle < 1 || handle > (int)_sounds.size() || !_sounds[handle - 1]) return;
	if (_synth) for (int c = 0; c < 16; c++) _synth->silence(_sounds[handle - 1]->slot * 16 + c);
	_sounds[handle - 1].reset();
	assignVoices();
}

void SoundSystem::play(int handle, int loop, int volume, int priority, bool bed) {
	std::lock_guard<std::mutex> lk(_mu);
	if (handle < 1 || handle > (int)_sounds.size() || !_sounds[handle - 1]) return;
	Playing &p = *_sounds[handle - 1];
	p.priority = priority;
	p.bed = bed;
	p.next = 0; p.tick = 0; p.elapsed = 0;
	p.playing = !p.song.events.empty();
	p.paused = false;
	p.pauses = 0;
	p.infinite = loop == -1 || loop == 0xffff;
	p.loopsLeft = loop > 0 && loop != 0xffff ? loop : 1;
	p.vol = volume;
	p.signal = 0; p.dataInc = 0; p.fadeTarget = -1;
	if (!p.playing) p.signal = -1;   // nothing to play: finish immediately so the script gets its cue
	p.started = ++_playSerial;
	if (_synth) for (int c = 0; c < 16; c++) { _synth->control(p.slot * 16 + c, 7, 100); _synth->control(p.slot * 16 + c, 10, 64); }
	assignVoices();
}

void SoundSystem::setPriority(int handle, int priority) {
	std::lock_guard<std::mutex> lk(_mu);
	if (handle < 1 || handle > (int)_sounds.size() || !_sounds[handle - 1]) return;
	_sounds[handle - 1]->priority = priority;
	assignVoices();
}

void SoundSystem::stop(int handle) {
	std::lock_guard<std::mutex> lk(_mu);
	if (handle < 1 || handle > (int)_sounds.size() || !_sounds[handle - 1]) return;
	Playing &p = *_sounds[handle - 1];
	p.playing = false;
	if (_synth) for (int c = 0; c < 16; c++) _synth->silence(p.slot * 16 + c);
	assignVoices();
}

void SoundSystem::stopAll() {
	std::lock_guard<std::mutex> lk(_mu);
	for (auto &p : _sounds) if (p) { p->playing = false; if (_synth) for (int c = 0; c < 16; c++) _synth->silence(p->slot * 16 + c); }
	assignVoices();
}

void SoundSystem::reset() {
	std::lock_guard<std::mutex> lk(_mu);
	for (auto &p : _sounds) if (p && _synth) for (int c = 0; c < 16; c++) _synth->silence(p->slot * 16 + c);
	_sounds.clear();
	assignVoices();
	_speechOn = false; _speechVmOn = false; _speechPaused = false;
	_vmTick = 0; _tickFrac = 0;
}

void SoundSystem::pause(int handle, bool on, bool counted) {
	std::lock_guard<std::mutex> lk(_mu);
	auto setp = [&](Playing &p) {
		if (counted) { if (on) p.pauses++; else if (p.pauses > 0) p.pauses--; p.paused = p.pauses > 0; }
		else p.paused = on;
		if (on && _synth) for (int c = 0; c < 16; c++) _synth->silence(p.slot * 16 + c);
	};
	if (handle == 0) for (auto &p : _sounds) { if (p) setp(*p); }
	else if (handle >= 1 && handle <= (int)_sounds.size() && _sounds[handle - 1]) setp(*_sounds[handle - 1]);
	assignVoices();
}

void SoundSystem::setVolume(int handle, int vol) {
	std::lock_guard<std::mutex> lk(_mu);
	if (handle >= 1 && handle <= (int)_sounds.size() && _sounds[handle - 1]) _sounds[handle - 1]->vol = vol;
}
void SoundSystem::setLoop(int handle, int loop) {
	std::lock_guard<std::mutex> lk(_mu);
	if (handle >= 1 && handle <= (int)_sounds.size() && _sounds[handle - 1]) {
		Playing &p = *_sounds[handle - 1];
		p.infinite = loop == -1 || loop == 0xffff;
		p.loopsLeft = loop > 0 && loop != 0xffff ? loop : 1;
	}
}
void SoundSystem::fade(int handle, int target, int every, int step, bool stopAfter) {
	std::lock_guard<std::mutex> lk(_mu);
	if (handle >= 1 && handle <= (int)_sounds.size() && _sounds[handle - 1]) {
		Playing &p = *_sounds[handle - 1];
		p.fadeTarget = target; p.fadeEvery = std::max(1, every); p.fadeStep = std::max(1, step); p.fadeCount = 0; p.fadeStop = stopAfter;
	}
}
void SoundSystem::sendMidi(int handle, int channel, int status, int a, int b) {
	std::lock_guard<std::mutex> lk(_mu);
	if (handle < 1 || handle > (int)_sounds.size() || !_sounds[handle - 1] || !_synth) return;
	MidiEvent e;
	e.status = (uint8_t)((status & 0xf0) | (channel & 15)); e.a = (uint8_t)a; e.b = (uint8_t)b;
	dispatch(*_sounds[handle - 1], e);
}

bool SoundSystem::signalOf(int handle, int &signal, int &dataInc, int &min, int &sec, int &frame) {
	std::lock_guard<std::mutex> lk(_mu);
	if (handle < 1 || handle > (int)_sounds.size() || !_sounds[handle - 1]) return false;
	Playing &p = *_sounds[handle - 1];
	signal = p.signal; dataInc = p.dataInc;
	p.signal = 0;
	min = p.elapsed / 3600; sec = (p.elapsed / 60) % 60; frame = p.elapsed % 60;
	return true;
}

bool SoundSystem::isPlaying(int handle) {
	std::lock_guard<std::mutex> lk(_mu);
	return handle >= 1 && handle <= (int)_sounds.size() && _sounds[handle - 1] && _sounds[handle - 1]->playing;
}

void SoundSystem::dispatch(Playing &p, const MidiEvent &e) {
	int ch = p.slot * 16 + e.channel();
	switch (e.status & 0xf0) {
	case 0x80: _synth->noteOff(ch, e.a); break;
	case 0x90: if (p.on[e.channel()]) _synth->noteOn(ch, e.a, e.b * effVol(p) / 127); break;   // no device channel: silent
	case 0xb0:
		if (e.channel() == 15) break;                    // SCI control channel
		if (e.a == 7) { p.chanVol[e.channel()] = e.b; _synth->control(ch, 7, e.b * effVol(p) / 127); }
		else if (e.a == 0x4b || e.a == 0x4c || e.a == 0x4e || e.a == 0x50 || e.a >= 0x60) break;   // SCI-specific, not MIDI
		else _synth->control(ch, e.a, e.b);
		break;
	case 0xc0: if (e.channel() != 15) _synth->program(ch, e.a); break;
	case 0xe0: _synth->pitchBend(ch, e.a | (e.b << 7)); break;
	default: break;
	}
}

void SoundSystem::advance(Playing &p) {
	if (!p.playing || p.paused) return;
	p.elapsed++;
	if (p.fadeTarget >= 0 && ++p.fadeCount >= p.fadeEvery) {
		p.fadeCount = 0;
		if (p.vol > p.fadeTarget) p.vol = std::max(p.fadeTarget, p.vol - p.fadeStep);
		else if (p.vol < p.fadeTarget) p.vol = std::min(p.fadeTarget, p.vol + p.fadeStep);
		if (p.vol == p.fadeTarget) {
			p.fadeTarget = -1;
			if (p.fadeStop) { p.playing = false; p.signal = -1; _voicesDirty = true; for (int c = 0; c < 16; c++) _synth->silence(p.slot * 16 + c); return; }
		}
		for (int c = 0; c < 16; c++) _synth->control(p.slot * 16 + c, 7, 100 * effVol(p) / 127);
	}
	while (p.next < p.song.events.size() && p.song.events[p.next].tick <= p.tick) {
		const MidiEvent &e = p.song.events[p.next++];
		if (e.status == 0xfc) continue;
		dispatch(p, e);
	}
	p.tick++;
	if (p.next >= p.song.events.size() || p.tick > p.song.endTick + 1) {
		if (p.infinite || --p.loopsLeft > 0) {
			for (int c = 0; c < 16; c++) _synth->silence(p.slot * 16 + c);
			p.next = 0; p.tick = 0;
			if (p.song.loopTick > 0) {      // resume at the loop point
				p.tick = (uint32_t)p.song.loopTick;
				while (p.next < p.song.events.size() && p.song.events[p.next].tick < p.tick) {
					const MidiEvent &e = p.song.events[p.next++];
					if ((e.status & 0xf0) == 0xc0 || (e.status & 0xf0) == 0xb0) dispatch(p, e);   // restore programs/volumes
				}
			}
		} else {
			p.playing = false;
			p.signal = -1;
			_voicesDirty = true;
			for (int c = 0; c < 16; c++) _synth->silence(p.slot * 16 + c);
		}
	}
}

bool SoundSystem::speechImplemented(const std::string &key) const {
	return (key == "cdaudio" && const_cast<SoundSystem *>(this)->cdAudioAvailable()) || key == "dac-sb" || key == "dac-tandy" || key == "dac-ps1" || key == "dac-disney";
}

// Each digital output is emulated by its original sample rate and resolution.
bool SoundSystem::cdAudioAvailable() {
	if (_cdProbed) return !_cdBin.empty();
	_cdProbed = true;
	std::vector<std::string> cues;
	if (const char *e = getenv("JONES_CDCUE")) cues.push_back(e);
	for (const char *d : {"", "cd/", "../", "../cd/", "../cdimage/jonefast/cd/", "../../cdimage/jonefast/cd/", "cdimage/jonefast/cd/"})
		for (const char *n : {"Jones.cue", "jones.cue", "JONES.CUE", "CD.CUE", "cd.cue"}) cues.push_back(_rm.dirContaining("cdaudio.map") + "/" + d + n);
	for (auto &c : cues) {
		std::ifstream f(c);
		if (!f) continue;
		std::string line, bin; bool inAudio = false; int mm = -1, ss = 0, ff = 0;
		while (std::getline(f, line)) {
			size_t q = line.find('"');
			if (line.find("FILE") != std::string::npos && q != std::string::npos) bin = line.substr(q + 1, line.rfind('"') - q - 1);
			if (line.find("TRACK") != std::string::npos) inAudio = line.find("AUDIO") != std::string::npos;
			if (inAudio && line.find("INDEX 01") != std::string::npos) sscanf(line.c_str() + line.find("INDEX 01") + 8, "%d:%d:%d", &mm, &ss, &ff);
		}
		if (bin.empty() || mm < 0) continue;
		std::string dir = c.substr(0, c.find_last_of("/\\") + 1);
		if (!fileExists(dir + bin)) continue;
		_cdBin = dir + bin;
		_cdStart = ((uint64_t)(mm * 60 + ss) * 75 + ff) * 2352;
		break;
	}
	if (_cdBin.empty()) return false;
	loadCdMap();
	return !_cdMap.empty();
}

// cdaudio.map: the CD's speech clips, {u16 id, u32 sector offset (low 28 bits), u32 sectors}. It sits with the CD scripts,
// so it is there with or without the disc image.
void SoundSystem::loadCdMap() {
	if (_cdMapLoaded) return;
	_cdMapLoaded = true;
	const std::string dir = _rm.dirContaining("cdaudio.map");
	if (dir.empty()) return;
	std::ifstream f(dir + "/cdaudio.map", std::ios::binary);
	std::vector<uint8_t> m((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
	for (size_t i = 0; i + 10 <= m.size(); i += 10) {
		int id = m[i] | (m[i + 1] << 8);
		if (id == 0xffff) break;
		uint32_t off = (m[i + 2] | (m[i + 3] << 8) | (m[i + 4] << 16) | (m[i + 5] << 24)) & 0x0fffffff;
		uint32_t sz = m[i + 6] | (m[i + 7] << 8) | (m[i + 8] << 16) | ((uint32_t)m[i + 9] << 24);
		_cdMap[id] = {off, sz};
	}
}

std::string SoundSystem::selectSpeech(const std::string &key0) {
	std::string key = key0 == "dac-ps1" ? "dac-tandy" : key0;
	std::lock_guard<std::mutex> lk(_mu);
	if (!speechImplemented(key)) return _speechKey;
	_speechKey = key;
	_cdMode = key == "cdaudio";
	if (key == "cdaudio") return key;
	if (key == "dac-sb") { _dacRate = 0; _dacBits = 8; }   // clean: interpolated and smoothed (0 = no emulated hold rate)
	else if (key == "dac-tandy") { _dacRate = 7000; _dacBits = 6; }
	else if (key == "dac-ps1") { _dacRate = 7000; _dacBits = 6; }
	else { _dacRate = 7000; _dacBits = 8; }   // Disney Sound Source
	return key;
}

int SoundSystem::speechPlay(int number) {
	const int len = speechPlayOutput(number);
	if (!cdLineLengths) return len;
	loadCdMap();
	if (_cdMap.empty()) return len;   // no CD scripts: nothing to agree on
	auto c = _cdMap.find(number);
	const int cdLen = c == _cdMap.end() ? 0 : (int)((int64_t)c->second.size * 60 / 75);
	std::lock_guard<std::mutex> lk(_mu);
	if (cdLen == 0) _speechOn = false;   // the CD has no such line: none is heard, as on the CD
	_speechVmLen = cdLen; _speechVmPos = 0; _speechVmOn = cdLen > 0; _speechPaused = false;
	if (len != cdLen) LOGI("speech %d: %d ticks on this output, %d (CD) for the game", number, len, cdLen);
	return cdLen;
}

int SoundSystem::speechPlayOutput(int number) {
	_speechNum = number;
	{ std::lock_guard<std::mutex> lk(_mu); _speechHeld = false; }
	// All file reading happens before the lock is taken (only the game thread uses the maps), so a slow disk or CD
	// image read never stalls the audio thread; the lock covers just the hand-over of the finished clip.
	const bool silent = _rm.policy().speech == 0 && _rm.hasSet(0);   // floppy speech data: the floppy build has no speech
	if (silent && (!silentLines || _rm.dirContaining("audio001.map").empty())) return 0;
	if (!_speechMapLoaded) {
		_speechMapLoaded = true;
		std::ifstream f(_rm.dirContaining("audio001.map") + "/audio001.map", std::ios::binary);
		std::vector<uint8_t> m((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
		for (size_t i = 0; i + 10 <= m.size(); i += 10) {
			int id = m[i] | (m[i + 1] << 8);
			if (id == 0xffff) break;
			uint32_t off = (m[i + 2] | (m[i + 3] << 8) | (m[i + 4] << 16) | (m[i + 5] << 24)) & 0x0fffffff;
			uint32_t sz = m[i + 6] | (m[i + 7] << 8) | (m[i + 8] << 16) | ((uint32_t)m[i + 9] << 24);
			_speechMap[id] = {off, sz};
		}
	}
	if (silent) {
		// The CD's clip index is here: the line takes its spoken time in silence, so the talker's mouth moves (lip sync)
		// and the caption stays up as long as the line would have been heard, as the floppy kept its printed text up.
		auto it = _speechMap.find(number);
		std::lock_guard<std::mutex> lk(_mu);
		_speechOn = false; _speechVmOn = false;
		if (it == _speechMap.end()) return 0;
		const int len = (int)((int64_t)it->second.size * 60 / std::max(1, _speechRate));
		_speechVmLen = len; _speechVmPos = 0; _speechVmOn = len > 0; _speechPaused = false;
		return len;
	}
	if (_cdMode) {
		auto c = _cdMap.find(number);
		if (c == _cdMap.end()) { std::lock_guard<std::mutex> lk(_mu); _speechOn = false; _speechVmOn = false; return 0; }
		std::ifstream f(_cdBin, std::ios::binary);
		if (!f) { std::lock_guard<std::mutex> lk(_mu); _speechOn = false; _speechVmOn = false; return 0; }
		size_t bytes = (size_t)c->second.size * 2352;
		std::vector<int16_t> clip(bytes / 2, 0);
		f.seekg((std::streamoff)(_cdStart + (uint64_t)c->second.offset * 2352));
		f.read((char *)clip.data(), bytes);
		int len = (int)((int64_t)c->second.size * 60 / 75);
		{
			std::lock_guard<std::mutex> lk(_mu);
			_cdClip.swap(clip);
			_speechPos = 0; _speechFrac = 0; _speechOn = true; _speechPaused = false;
			_speechVmLen = len; _speechVmPos = 0; _speechVmOn = len > 0;
		}
		LOGI("speech %d: CD audio, %d ticks", number, len);
		return len;
	}
	auto it = _speechMap.find(number);
	std::vector<uint8_t> clip;
	if (it != _speechMap.end()) {
		std::ifstream f(_rm.dirContaining("audio001.002") + "/audio001.002", std::ios::binary);
		if (f) {
			clip.assign(it->second.size, 128);
			f.seekg(it->second.offset);
			f.read((char *)clip.data(), it->second.size);
		}
	}
	int len;
	{
		std::lock_guard<std::mutex> lk(_mu);
		_speechOn = false; _speechVmOn = false;
		if (clip.empty()) return 0;
		_speech.swap(clip);
		_speechPos = 0; _speechFrac = 0; _speechOn = true; _speechPaused = false;
		len = (int)((int64_t)_speech.size() * 60 / std::max(1, _speechRate));
		_speechVmLen = len; _speechVmPos = 0; _speechVmOn = len > 0;
	}
	LOGI("speech %d: %s, %d ticks", number, _speechKey.c_str(), len);
	return len;
}

int SoundSystem::speechPreload(int number) {
	const int len = speechPlay(number);
	std::lock_guard<std::mutex> lk(_mu);
	_speechHeld = _speechOn || _speechVmOn;
	return len;
}

int SoundSystem::speechStart(int number) {
	{
		std::lock_guard<std::mutex> lk(_mu);
		if (_speechHeld && number == _speechNum) {
			_speechHeld = false;
			_speechPos = 0; _speechFrac = 0; _speechVmPos = 0; _speechPaused = false;
			return _speechVmLen;
		}
		_speechHeld = false;
	}
	return speechPlay(number);
}

void SoundSystem::speechStop() { std::lock_guard<std::mutex> lk(_mu); _speechOn = false; _speechVmOn = false; _speechHeld = false; }
void SoundSystem::speechPause(bool on) { std::lock_guard<std::mutex> lk(_mu); _speechPaused = on; }
int SoundSystem::speechPosition() {
	std::lock_guard<std::mutex> lk(_mu);
	if (_speechHeld) return 0;   // preloaded: the driver reports 0 until it is played
	if (_external) return _speechVmOn ? _speechVmPos : -1;   // the game's clock, not the audio device's
	if (!_speechOn) return -1;
	if (_cdMode) return (int)((int64_t)_speechPos * 60 / kSampleRate);
	return (int)((int64_t)_speechPos * 60 / std::max(1, _speechRate));
}

void SoundSystem::advanceTo(uint32_t tick) {
	std::lock_guard<std::mutex> lk(_mu);
	if (_vmTick < tick) _lastAdvance = std::chrono::steady_clock::now();
	while (_vmTick < tick) {
		_vmTick++;
		if (_timed) _timed->tickNow = _vmTick;
		tickAll();
		if (_speechVmOn && !_speechPaused && !_speechHeld && ++_speechVmPos >= _speechVmLen) _speechVmOn = false;
	}
}

// One 60 Hz sequencer tick: every sound's events, then the driver's own service call.
void SoundSystem::tickAll() {
	if (!_synth) return;
	for (auto &p : _sounds) if (p) advance(*p);
	if (_voicesDirty) assignVoices();
	_synth->tick();
}

// Outputs with a fixed set of hardware voices (CMS, Tandy) get them per channel, as the SCI
// interpreter hands them out: sound effects before music, newer sounds before older ones, and within
// a sound by channel priority, each channel up to the voice count in its header.
void SoundSystem::assignVoices() {
	_voicesDirty = false;
	if (!_synth) return;
	if (usesChannelMap()) { mapChannels(); return; }
	for (auto &p : _sounds) if (p) for (int c = 0; c < 16; c++) p->on[c] = true;
	int left = _synth->hardwareVoices();
	if (!left) return;
	std::vector<const Playing *> order;
	for (auto &p : _sounds) if (p && p->playing && !p->paused) order.push_back(p.get());
	std::stable_sort(order.begin(), order.end(), [](const Playing *a, const Playing *b) {
		if (a->effect != b->effect) return a->effect;
		return a->started > b->started;
	});
	std::map<int, int> want;
	for (const Playing *p : order)
		for (auto &c : p->voices) {
			int n = std::min(c.voices, left);
			if (n <= 0) continue;
			want[p->slot * 16 + c.channel] += n;
			left -= n;
		}
	for (auto &kv : _voicesSent) {   // take voices away first so they are free for the others
		auto w = want.find(kv.first);
		int n = w == want.end() ? 0 : w->second;
		if (n < kv.second) _synth->control(kv.first, 75, n);
	}
	for (auto &kv : want) {
		auto s = _voicesSent.find(kv.first);
		if (s == _voicesSent.end() || s->second < kv.second) _synth->control(kv.first, 75, kv.second);
	}
	_voicesSent = want;
}

bool SoundSystem::usesChannelMap() const {
	// MT-32 only with the module itself: the soundfont stand-in has no custom timbres for a moved part to play.
	return _musicKey == "sb" || _musicKey == "pas" || _musicKey == "cms" || _musicKey == "tandy" || _musicKey == "ps1" || _musicKey == "speaker" ||
	       (_musicKey == "mt32" && !_mt32Roms.empty());
}

// scidhv 2097:0a15 (re/scidhv/decomp/sound-tables.txt). The play list runs by sound priority, highest first, a newer
// sound ahead of older ones of the same priority (2097:080d). Each sound's channels, in track order, get a device
// channel within the driver's range and their voices; a channel with header priority p > 0 is non-essential and ranks
// 16 - p + 16 * (its sound's place in the list) - the highest number goes first when room is needed. A non-essential
// channel that does not fit is left out; an essential one (p = 0) takes the place and voices of non-essential ones,
// and if even that is not enough the whole sound is left out. Channels left out are silent.
void SoundSystem::mapChannels() {
	const bool mt32 = _musicKey == "mt32";
	const int first = _musicKey == "tandy" || _musicKey == "ps1" || mt32 ? 1 : 0, last = mt32 ? 8 : 15;   // driver fn 1: CL / CH
	int freeV = polyphony();                                                              // driver fn 0: CL
	struct Dev { const Playing *s = nullptr; int c = -1, voices = 0, prio = 0; bool dr = false; };
	Dev map[16];
	std::vector<Playing *> list;
	for (auto &p : _sounds) if (p && p->playing) list.push_back(p.get());
	std::stable_sort(list.begin(), list.end(), [](const Playing *a, const Playing *b) {
		return a->priority != b->priority ? a->priority > b->priority : a->started > b->started;
	});
	auto lowest = [&]() {   // the mapped channel with the highest rank number (first of equals); -1 if all are essential
		int best = -1, hi = 0;
		for (int d = 0; d < 16; d++) if (map[d].prio > hi) { hi = map[d].prio; best = d; }
		return best;
	};
	auto evict = [&](int d) { freeV += map[d].voices; map[d] = Dev(); };
	const bool cdServer = _rm.hasSet(0) || _rm.hasSet(1) ? _rm.policy().logic == 1 : _rm.layout() == "4/28";
	if (!cdServer) {
		// The floppy interpreter (sciv256 2181:0bd0) is simpler: slot 0 of its list is never filled, so every sound
		// takes this path. A channel takes the highest free device channel if its voices are free; otherwise it pushes
		// out mapped channels that rank below it (any channel may, not only essential ones), lowest first, until its
		// voices are free, and takes the last one's place. An essential channel that cannot be placed leaves the whole
		// sound out. No header flags, no playBed, no channel kept on its own number.
		for (size_t i = 0; i < list.size(); i++) {
			const Playing *s = list[i];
			if (s->paused) continue;
			Dev backup[16];
			std::copy(map, map + 16, backup);
			const int backupFree = freeV, base = 16 * ((int)i + 1);
			bool failed = false;
			for (int c : s->order) {
				if (c >= 15) continue;
				const int need = s->fVoices[c], prio = s->fPrio[c] ? 16 - s->fPrio[c] + base : 0;
				int dh = -1;
				bool already = false;
				for (int d = first; d <= last; d++) {
					if (map[d].s == s && map[d].c == c) { already = true; break; }
					if (!map[d].s) dh = d;
				}
				if (already) continue;
				if (dh >= 0 && need <= freeV) { map[dh] = Dev{s, c, need, prio, false}; freeV -= need; continue; }
				int tmp = freeV, thr = 0;
				std::vector<int> cands;
				bool placed = false;
				for (;;) {
					int best = -1, hi = 0;
					for (int d = first; d <= last; d++) {
						const int r = map[d].prio;
						if (r > prio && (thr == 0 || r < thr) && r > hi) { hi = r; best = d; }
					}
					if (best < 0) break;
					thr = hi;
					cands.push_back(best);
					tmp += map[best].voices;
					if (need <= tmp) {
						for (int d : cands) evict(d);
						map[best] = Dev{s, c, need, prio, false};
						freeV -= need;
						placed = true;
						break;
					}
				}
				if (!placed && !prio) { failed = true; break; }
			}
			if (failed) { std::copy(backup, backup + 16, map); freeV = backupFree; }
		}
	}
	for (size_t i = 0; i < list.size() && cdServer; i++) {
		const Playing *s = list[i];
		if (s->paused) continue;
		Dev backup[16];
		std::copy(map, map + 16, backup);
		const int backupFree = freeV, bp = 16 * (int)i;
		bool failed = false;
		for (int c : s->order) {
			if (c == 15 || s->dontMap[c] || s->muted[c]) continue;
			const int need = s->chVoices[c], prio = s->chPrio[c] ? 16 - s->chPrio[c] + bp : 0;
			const bool dr = s->dontRemap[c] || s->bed;
			int dh = -1;
			if (dr && !map[c].s) dh = c;
			else {
				bool already = false;
				for (int d = 0; d < 16; d++) {
					if (!map[d].s) { if (d >= first && d <= last) dh = d; }
					else if (map[d].s == s && map[d].c == c) { already = true; break; }
				}
				if (already) continue;
				if (dh < 0) {
					if (prio) continue;
					dh = lowest();
					if (dh < 0) { failed = true; break; }
					evict(dh);
				}
			}
			bool skip = false;
			while (need > freeV) {
				if (prio) { skip = true; break; }
				int e = lowest();
				if (e < 0) { failed = true; break; }
				evict(e);
			}
			if (failed) break;
			if (skip) continue;
			map[dh] = Dev{s, c, need, prio, dr};
			freeV -= need;
			if (!dr || dh == c) continue;
			if (!map[c].dr) { std::swap(map[dh], map[c]); continue; }   // its own channel's holder can move
			if (prio) { evict(dh); continue; }                          // collision, this one non-essential: dropped
			if (map[c].prio == 0) { failed = true; break; }             // two essential channels want the same number
			// It takes the place of the non-essential one holding its number. The original subtracts the voices a
			// second time here (2097:0efd-0f29: placed at dh, then moved without giving dh's back): kept as it is.
			freeV += map[c].voices;
			map[c] = Dev{s, c, need, prio, true};
			map[dh] = Dev();
			freeV -= need;
		}
		if (failed) { std::copy(backup, backup + 16, map); freeV = backupFree; }
	}
	// Where each placed channel ends up (CD 2097:104f-130b, floppy 2181:100b-10fb). A channel kept on its own number
	// stays there. Any other one goes back to the device channel it had in the last map, if it had one (CD: within the
	// driver's range, and not a number kept by another; floppy: any free one). The rest, in the order of the channels
	// they were given above, take the highest free device channel from the top of the range down - so a sound started
	// alone ends up in its track order from the bottom up. The interpreter maps again on every play and stop, so a
	// sound started again (freed and played: a new serial here) is placed afresh. Only the MT-32 hears the numbers.
	{
		Dev fin[16];
		bool keep[16];
		for (int d = 0; d < 16; d++) keep[d] = map[d].s && map[d].dr;
		for (int d = 0; d < 16; d++) {
			if (!map[d].s) continue;
			if (keep[d] && cdServer) { fin[d] = map[d]; map[d] = Dev(); continue; }
			const int lo = cdServer ? first : 0, hi = cdServer ? last : 15;
			for (int e = lo; e <= hi; e++) {
				if (_prevOwner[e] != map[d].s->started || _prevChannel[e] != map[d].c) continue;
				if (cdServer ? !keep[e] : !fin[e].s) { fin[e] = map[d]; map[d] = Dev(); }
				break;
			}
		}
		int top = last + 1;
		for (int d = 0; d < 16; d++) {
			if (!map[d].s) continue;
			int b = top;
			do b--; while (b >= 0 && fin[b].s);
			if (b < 0) break;
			top = b;
			fin[b] = map[d];
		}
		for (int d = 0; d < 16; d++) {
			map[d] = fin[d];
			_prevOwner[d] = map[d].s ? map[d].s->started : 0;
			_prevChannel[d] = map[d].s ? map[d].c : -1;
		}
	}
	if (getenv("JONES_CHANNEL_MAP")) {   // debugging: the map as the original would leave it
		std::string m;
		for (int d = 0; d < 16; d++) if (map[d].s) m += " " + std::to_string(d) + "=" + std::to_string(map[d].s->number) + ":" + std::to_string(map[d].c) + "v" + std::to_string(map[d].voices);
		std::string off;
		for (const Playing *p : list) {
			if (p->paused) continue;
			for (int c : p->order) {
				if (c == 15 || p->dontMap[c]) continue;
				bool got = false;
				for (int d = 0; d < 16; d++) if (map[d].s == p && map[d].c == c) got = true;
				if (!got && off.find(" " + std::to_string(p->number) + ":" + std::to_string(c) + " ") == std::string::npos) off += " " + std::to_string(p->number) + ":" + std::to_string(c) + " ";
			}
		}
		LOGI("channel map (%d voices free):%s%s%s", freeV, m.c_str(), off.empty() ? "" : " | silent:", off.c_str());
	}
	std::map<int, int> want;
	for (auto &p : _sounds) {
		if (!p) continue;
		bool on[16];
		for (int c = 0; c < 16; c++) on[c] = c == 15 || (cdServer && p->dontMap[c]);
		int dev[16];
		for (int c = 0; c < 16; c++) dev[c] = on[c] && c != 15 ? c : -1;
		for (int d = 0; d < 16; d++) if (map[d].s == p.get()) { on[map[d].c] = true; dev[map[d].c] = d; want[p->slot * 16 + map[d].c] = map[d].voices; }
		if (mt32 && _synth) for (int c = 0; c < 15; c++) _synth->routeChannel(p->slot * 16 + c, dev[c]);
		for (int c = 0; c < 16; c++) {
			if (p->on[c] && !on[c] && _synth) _synth->silence(p->slot * 16 + c);   // lost its device channel: notes off
			p->on[c] = on[c];
		}
	}
	for (auto &kv : _voicesSent) {   // take voices away first so they are free for the others
		auto w = want.find(kv.first);
		int n = w == want.end() ? 0 : w->second;
		if (n < kv.second) _synth->control(kv.first, 75, n);
	}
	for (auto &kv : want) {
		auto s = _voicesSent.find(kv.first);
		if (s == _voicesSent.end() || s->second != kv.second) _synth->control(kv.first, 75, kv.second);
	}
	_voicesSent = want;
}

void SoundSystem::hostPause(bool on) {
	std::lock_guard<std::mutex> lk(_mu);
	if (on) { if (_hostPause++ == 0) { _fadeOut = kPauseFade - _fadeIn; _fadeIn = 0; } }   // a fade-in under way turns round where it is
	else if (_hostPause > 0 && --_hostPause == 0) { _fadeIn = kPauseFade - _fadeOut; _fadeOut = 0; if (_volumesDirty) sendVolumes(); }
}

void SoundSystem::render(int16_t *out, int frames) {
	std::lock_guard<std::mutex> lk(_mu);
	if (_hostPause > 0) {
		std::fill(out, out + frames * 2, (int16_t)0);
		int n = std::min(frames, _fadeOut);
		if (n > 0) {
			renderNow(out, n);
			for (int i = 0; i < n; i++) {
				int g = (_fadeOut - i) * 256 / kPauseFade;
				out[2 * i] = (int16_t)(out[2 * i] * g >> 8); out[2 * i + 1] = (int16_t)(out[2 * i + 1] * g >> 8);
			}
			_fadeOut -= n;
		}
		mixClick(out, frames);
		return;
	}
	renderNow(out, frames);
	for (int i = 0; i < frames && _fadeIn > 0; i++, _fadeIn--) {
		int g = (kPauseFade - _fadeIn) * 256 / kPauseFade;
		out[2 * i] = (int16_t)(out[2 * i] * g >> 8); out[2 * i + 1] = (int16_t)(out[2 * i + 1] * g >> 8);
	}
	mixClick(out, frames);
}

void SoundSystem::mixClick(int16_t *out, int frames) {   // under the lock
	for (int i = 0; i < frames * 2 && _clickPos < _click.size(); i++, _clickPos++) {
		int v = out[i] + _click[_clickPos] * _sfxGain / 100;
		out[i] = (int16_t)std::max(-32768, std::min(32767, v));
	}
}

void SoundSystem::renderNow(int16_t *out, int frames) {
	std::fill(out, out + frames * 2, (int16_t)0);
	const int perTick = kSampleRate / 60;   // 735 frames
	int done = 0;
	// The game's clock stopped (see _stalled): fade the music out and hold it; fade it back in when the clock moves.
	const bool stall = _external && _timed && _vmTick > 0 &&
	                   std::chrono::steady_clock::now() - _lastAdvance > std::chrono::milliseconds(kStallMs);
	if (stall && !_stalled) { _stalled = true; _stallFadeOut = kPauseFade; LOGI("music held: the game's clock stopped"); }
	if (!stall && _stalled) { _stalled = false; _stallFadeIn = kPauseFade; }
	while (done < frames) {
		int n = std::min(frames - done, perTick - _tickFrac);
		if (_stalled) {   // held: only the fade-out is rendered, the rest stays silent and the music's timeline does not move
			int f = std::min(n, _stallFadeOut);
			if (_synth && f > 0) {
				_synth->render(out + done * 2, f);
				for (int i = 0; i < f; i++) {
					int g = (_stallFadeOut - i) * 256 / kPauseFade;
					out[2 * (done + i)] = (int16_t)(out[2 * (done + i)] * g >> 8); out[2 * (done + i) + 1] = (int16_t)(out[2 * (done + i) + 1] * g >> 8);
				}
				_stallFadeOut -= f;
			}
			done += n;
			continue;
		}
		if (_synth) _synth->render(out + done * 2, n);
		for (int i = 0; i < n && _stallFadeIn > 0; i++, _stallFadeIn--) {
			int g = (kPauseFade - _stallFadeIn) * 256 / kPauseFade;
			out[2 * (done + i)] = (int16_t)(out[2 * (done + i)] * g >> 8); out[2 * (done + i) + 1] = (int16_t)(out[2 * (done + i) + 1] * g >> 8);
		}
		done += n;
		_tickFrac += n;
		if (_tickFrac >= perTick) {
			_tickFrac = 0;
			if (!_external) tickAll();
		}
	}
	if (_master < 15 && !_synthMaster) {   // music: the mixer applies the master volume unless the synth did
		int g = _master * 256 / 15;
		for (int i = 0; i < frames * 2; i++) out[i] = (int16_t)(out[i] * g >> 8);
	}
	int16_t *const mix = out;            // speech is mixed on its own and scaled by the master volume, then added
	_speechBuf.assign((size_t)frames * 2, 0);
	out = _speechBuf.data();
	if (_speechHeld) {
		// preloaded: silent until played
	} else if (_speechOn && !_speechPaused && _cdMode) {
		for (int i = 0; i < frames; i++) {
			if ((_speechPos + 1) * 2 > _cdClip.size()) { _speechOn = false; break; }
			int a = out[2 * i] + _cdClip[_speechPos * 2] * _speechVol * _speechGain / 12700, b = out[2 * i + 1] + _cdClip[_speechPos * 2 + 1] * _speechVol * _speechGain / 12700;
			out[2 * i] = (int16_t)std::max(-32768, std::min(32767, a));
			out[2 * i + 1] = (int16_t)std::max(-32768, std::min(32767, b));
			_speechPos++;
		}
	} else if (_speechOn && !_speechPaused) {
		// A Sound Blaster plays at 1,000,000 / (256 - time constant) Hz, and audblast.drv sends the time constant
		// 256 - 1,000,000 / rate (rounded down): 11025 Hz comes out as 11111 Hz. The game times lines at the nominal rate.
		const int playRate = _speechKey == "dac-sb" && _speechRate > 3906 ? 1000000 / (1000000 / _speechRate) : _speechRate;
		double step = (double)playRate / kSampleRate;
		if (_dacRate == 0) {
			// Clean voice: linear interpolation up to 44.1 kHz and a gentle low-pass at the clip's own bandwidth, so the
			// stair-steps and the hiss of 8-bit quantisation do not come through as scratchiness.
			static double lp = 0;
			const double a = 1.0 - std::exp(-2.0 * 3.14159265358979 * (0.42 * std::max(1, _speechRate)) / kSampleRate);
			for (int i = 0; i < frames && _speechOn; i++) {
				size_t idx = (size_t)_speechFrac;
				if (idx + 1 >= _speech.size()) { _speechOn = false; lp = 0; break; }
				double fr = _speechFrac - (double)idx;
				double v = ((int)_speech[idx] - 128) * (1.0 - fr) + ((int)_speech[idx + 1] - 128) * fr;
				lp += a * (v - lp);
				int s = (int)(lp * 200 * _speechVol * _speechGain / 12700);
				_speechFrac += step;
				_speechPos = (size_t)_speechFrac;
				int l = out[2 * i] + s, r = out[2 * i + 1] + s;
				out[2 * i] = (int16_t)std::max(-32768, std::min(32767, l));
				out[2 * i + 1] = (int16_t)std::max(-32768, std::min(32767, r));
			}
			goto speech_done;
		}
		// Emulated DAC: sample-and-hold at the chip's rate, crushed to its bit depth, then to 44.1 kHz.
		int shift = 8 - _dacBits;
		double holdStep = (double)_dacRate / kSampleRate;
		static double holdPhase = 0; static int held = 0;
		for (int i = 0; i < frames && _speechOn; i++) {
			holdPhase += holdStep;
			if (holdPhase >= 1.0) {
				holdPhase -= 1.0;
				size_t idx = (size_t)(_speechFrac);
				if (idx >= _speech.size()) { _speechOn = false; break; }
				int v = ((int)_speech[idx] - 128);
				held = ((v >> shift) << shift) * 200 * _speechVol * _speechGain / 12700;
			}
			// the clip advances at its own rate in real time, independent of the DAC's hold rate
			_speechFrac += step;
			_speechPos = (size_t)_speechFrac;
			if (_speechPos >= _speech.size()) { _speechOn = false; break; }
			int a = out[2 * i] + held, b = out[2 * i + 1] + held;
			out[2 * i] = (int16_t)std::max(-32768, std::min(32767, a));
			out[2 * i + 1] = (int16_t)std::max(-32768, std::min(32767, b));
		}
	}
	speech_done:
	{
		int g = _master * 256 / 15;
		for (int i = 0; i < frames * 2; i++) mix[i] = (int16_t)std::max(-32768, std::min(32767, mix[i] + (out[i] * g >> 8)));
	}
}

bool downloadSoundfont(const std::string &dest) {
	const char *url = "https://github.com/pianobooster/fluid-soundfont/releases/download/v3.1/FluidR3_GM.sf2";
	std::string tmp = dest + ".part";
	std::string cmd = std::string("curl -L --fail -o \"") + tmp + "\" " + url;
	fprintf(stderr, "Downloading soundfont (about 148 MB) from %s\n", url);
	if (std::system(cmd.c_str()) != 0) { std::remove(tmp.c_str()); return false; }
	std::ifstream f(tmp, std::ios::binary | std::ios::ate);
	if (!f || f.tellg() < 100000000) { f.close(); std::remove(tmp.c_str()); return false; }   // sanity: not an error page
	f.close();
	std::remove(dest.c_str());
	return std::rename(tmp.c_str(), dest.c_str()) == 0;
}

} // namespace jones
