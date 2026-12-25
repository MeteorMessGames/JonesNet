#include "audio.h"
#include "log.h"
#include "opl2.h"
#include "square_synth.h"
#include "adlib_synth.h"
#include "mt32_synth.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <deque>
#include <fstream>
#include <iterator>

#define TSF_IMPLEMENTATION
#include "../third_party/tsf.h"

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

struct PatchBank {
	struct Entry { int group = 0, number = 0, keyShift = 24, bender = 12; };
	Entry patch[128];
	std::string timbreName[64];
	int rhythmTimbre[128];          // by MIDI key; 127 = unused
	bool loaded = false;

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
		if (has(n, "Bell")) return 112;
		if (has(n, "Blip")) return 80;
		if (has(n, "Jackhammer") || has(n, "Hydrolic") || has(n, "JonesDrm")) return 118;
		if (has(n, "Anvil")) return 113;
		if (has(n, "Type") || has(n, "Time4")) return 115;
		return 98;
	}

	// General MIDI percussion key for a key on the MT-32 rhythm channel (0 = silent).
	int drumKey(int key) const {
		int t = rhythmTimbre[key & 127];
		if (t == 127) return 0;
		if (t < 64) {   // MT-32 ROM rhythm timbres (BD, SD, toms, hats, cymbals, percussion)
			static const uint8_t rom[64] = {35, 38, 50, 47, 41, 40, 42, 46, 49, 51, 56, 54, 62, 63, 64, 65, 66, 67, 68, 69, 70, 73, 74, 75,
			                                76, 77, 80, 81, 60, 61, 39, 44, 45, 48, 43, 52, 53, 55, 57, 58, 59, 71, 72, 78, 79, 82, 83, 84,
			                                85, 86, 87, 35, 38, 50, 47, 41, 40, 42, 46, 49, 51, 56, 54, 62};
			return rom[t];
		}
		const std::string &n = timbreName[(t - 64) & 63];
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
		int gm = prog & 127;
		int shift = 0;
		if (_bank && _bank->loaded) {
			const PatchBank::Entry &e = _bank->patch[prog & 127];
			gm = _bank->gmProgram(e);
			shift = e.keyShift - 24;
			tsf_channel_set_pitchrange(_f, ch, (float)std::max(1, std::min(24, e.bender)));
		}
		if (ch >= 0 && ch < (int)_shift.size() + 4096) { if ((int)_shift.size() <= ch) _shift.resize(ch + 1, 0); _shift[ch] = shift; }
		tsf_channel_set_presetnumber(_f, ch, gm, (ch & 15) == 9);
	}
	void control(int ch, int cc, int val) override { tsf_channel_midi_control(_f, ch, cc, val); }
	void noteOn(int ch, int key, int vel) override {
		if (vel == 0) { noteOff(ch, key); return; }
		tsf_channel_note_on(_f, ch, mapKey(ch, key), vel / 127.0f);
	}
	void noteOff(int ch, int key) override { tsf_channel_note_off(_f, ch, mapKey(ch, key)); }
	void pitchBend(int ch, int v) override { tsf_channel_set_pitchwheel(_f, ch, v); }
	void silence(int ch) override { tsf_channel_sounds_off_all(_f, ch); }
	void render(int16_t *out, int frames) override { tsf_render_short(_f, out, frames, 1); }
private:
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
		{"mt32", "Roland MT-32", DeviceKind::Music, 0x0c, true, "emulated with Munt when the MT-32 ROM files are present, otherwise MT-32 timbres mapped onto a General MIDI soundfont"},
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
