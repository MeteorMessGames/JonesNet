#include "mt32_synth.h"
#include "log.h"
#include "../third_party/mt32emu/mt32emu.h"
#include <algorithm>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cmath>
#include <fstream>
#include <map>

namespace jones {

namespace {

bool readFile(const std::string &path, std::vector<uint8_t> &out) {
	std::ifstream f(path, std::ios::binary);
	if (!f) return false;
	out.assign(std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>());
	return !out.empty();
}

bool exists(const std::string &p) { std::ifstream f(p, std::ios::binary); return (bool)f; }

// Sends what mt32.drv sends. A Roland data-set message: F0 41 10 16 12, three address bytes, the data, a checksum
// over address and data, F7 (the driver's routine at 03CB).
void dataSet(MT32Emu::Synth &s, uint32_t addr, const uint8_t *data, size_t n, bool queued = false) {
	std::vector<uint8_t> m{0xf0, 0x41, 0x10, 0x16, 0x12, (uint8_t)(addr >> 16), (uint8_t)(addr >> 8 & 0x7f), (uint8_t)(addr & 0x7f)};
	m.insert(m.end(), data, data + n);
	unsigned sum = 0;
	for (size_t i = 5; i < m.size(); i++) sum += m[i];
	m.push_back((uint8_t)(-(int)sum & 0x7f));
	m.push_back(0xf7);
	if (const char *f = getenv("JONES_SYSEXLOG")) {   // debugging: every setup message, as hex lines
		static FILE *sl = fopen(f, "w");
		if (sl) { for (uint8_t b : m) fprintf(sl, "%02X ", b); fprintf(sl, "\n"); fflush(sl); }
	}
	if (queued) s.playSysex(m.data(), (MT32Emu::Bit32u)m.size());   // in order with the queued notes
	else s.playSysexNow(m.data(), (MT32Emu::Bit32u)m.size());       // setup, before anything plays
}

// Roland addresses are three 7-bit bytes; the driver steps them with a carry from the low byte into the middle one.
uint32_t addrAdd(uint32_t a, int n) {
	int hi = a >> 16, mid = a >> 8 & 0x7f, lo = (a & 0x7f) + n;
	mid += lo >> 7; lo &= 0x7f;
	hi += mid >> 7; mid &= 0x7f;
	return (uint32_t)(hi << 16 | mid << 8 | lo);
}

// Munt's own messages: the module's display text goes to the log, debug chatter is dropped.
// Notes the module could not play for want of free partials are counted and logged now and then.
struct Reports : MT32Emu::ReportHandler3 {
	void printDebug(const char *, va_list) override {}
	void showLCDMessage(const char *m) override { LOGI("MT-32 display: %s", m); }
	void onNoteOnIgnored(MT32Emu::Bit32u need, MT32Emu::Bit32u free) override {
		if (++ignored % 50 == 1) LOGI("MT-32: note dropped, needs %u partials, %u free (%d dropped, %d cut short so far)", need, free, ignored, silenced);
	}
	void onPlayingPolySilenced(MT32Emu::Bit32u need, MT32Emu::Bit32u free) override {
		if (++silenced % 50 == 1) LOGI("MT-32: a playing note cut short for one needing %u partials, %u free (%d dropped, %d cut short so far)", need, free, ignored, silenced);
	}
	int ignored = 0, silenced = 0;
};

class Mt32Synth : public Synth {
public:
	Mt32Synth() : _synth(&_reports), _conv(nullptr) { _synth.setReportHandler3(&_reports); }
	~Mt32Synth() override {
		delete _conv;
		_synth.close();
		if (_ctl) MT32Emu::ROMImage::freeROMImage(_ctl);
		if (_pcm) MT32Emu::ROMImage::freeROMImage(_pcm);
	}

	bool open(const Mt32Roms &roms, const std::vector<uint8_t> &patch) {
		if (!readFile(roms.control, _ctlData) || !readFile(roms.pcm, _pcmData)) return false;
		_ctlFile.reset(new MT32Emu::ArrayFile(_ctlData.data(), _ctlData.size()));
		_pcmFile.reset(new MT32Emu::ArrayFile(_pcmData.data(), _pcmData.size()));
		_ctl = MT32Emu::ROMImage::makeROMImage(_ctlFile.get());
		_pcm = MT32Emu::ROMImage::makeROMImage(_pcmFile.get());
		if (!_ctl || !_pcm || !_ctl->getROMInfo() || !_pcm->getROMInfo()) {
			LOGW("MT-32: %s / %s are not MT-32 ROM images Munt knows", roms.control.c_str(), roms.pcm.c_str());
			return false;
		}
		// COARSE (the module's own 32 kHz output through its analogue filter), as ScummVM and most Munt players run it;
		// ACCURATE's 48 kHz output is audibly brighter than the module players know. JONES_MT32_ANALOG=0..3 overrides.
		const char *am = getenv("JONES_MT32_ANALOG");
		const auto mode = am ? (MT32Emu::AnalogOutputMode)atoi(am) : MT32Emu::AnalogOutputMode_COARSE;
		if (!_synth.open(*_ctl, *_pcm, mode)) return false;
		_synth.setMIDIDelayMode(MT32Emu::MIDIDelayMode_IMMEDIATE);   // as ScummVM; timing comes from TimedSynth
		_conv = new MT32Emu::SampleRateConverter(_synth, kSampleRate, MT32Emu::SamplerateConversionQuality_GOOD);
		LOGI("MT-32: %s with %s", _ctl->getROMInfo()->description, _pcm->getROMInfo()->description);
		upload(patch);
		return true;
	}

	// No ROM files: the program's own control image and samples (see syntheticImage).
	bool openSynthetic(const std::vector<uint8_t> &image, const std::vector<int16_t> &pcm, const std::vector<uint8_t> &patch) {
		if (!_synth.openSynthetic(image.data(), (const MT32Emu::Bit16s *)pcm.data(), MT32Emu::AnalogOutputMode_COARSE)) return false;
		_synth.setMIDIDelayMode(MT32Emu::MIDIDelayMode_IMMEDIATE);
		_conv = new MT32Emu::SampleRateConverter(_synth, kSampleRate, MT32Emu::SamplerateConversionQuality_GOOD);
		upload(patch);
		return true;
	}

	void program(int ch, int prog) override {
		State &st = _state[ch];
		st.program = prog & 127;
		int c = route(ch);
		if (c >= 0) sendProgram(c, st.program, st.pan);
	}
	// A program change resets the part on the module (its pan goes to the new patch's own setting), so as mt32.drv
	// (and ScummVM) do: none for the rhythm channel, none when the channel already has that patch, and the channel's
	// pan sent again right after one.
	void sendProgram(int c, int program, int pan) {
		if (c == 9 || program < 0 || _hwProgram[c] == program) return;
		_hwProgram[c] = program;
		send(0xc0 | c, program, 0);
		send(0xb0 | c, 10, pan);
	}
	void control(int ch, int cc, int val) override {
		if (cc == 75) { if (!_mapped) claim(ch, val); return; }
		State &st = _state[ch];
		// mt32.drv passes on modulation, volume, pan, hold and all-notes-off, and nothing else.
		switch (cc) {
		case 1: st.mod = val; break;
		case 7: st.volume = val; break;
		case 10: st.pan = val; break;
		case 64: st.hold = val; break;
		case 123: break;
		default: return;
		}
		int c = route(ch);
		if (c >= 0) send(0xb0 | c, cc, cc == 7 ? scaled(val) : val);
	}
	// mt32.drv (SetMasterVolume, 1000:0395) sends the game's volume 0..15 as the module's master volume (SysEx
	// 10 00 16) through its table at 1000:0158; channel volumes go out unchanged.
	bool masterVolume(int v) override {
		_master = std::max(0, std::min(15, v));
		dataSet(_synth, 0x100016, &kMasterTable[_master], 1, true);
		return true;
	}
	void noteOn(int ch, int key, int vel) override {
		int c = route(ch);
		if (c >= 0) send(0x90 | c, key & 127, std::max(0, std::min(127, vel)));
	}
	void noteOff(int ch, int key) override {
		int c = route(ch);
		if (c >= 0) send(0x90 | c, key & 127, 0);   // the driver sends a note-off as a zero-velocity note-on
	}
	void pitchBend(int ch, int v) override {
		_state[ch].bend = v & 0x3fff;
		int c = route(ch);
		if (c >= 0) send(0xe0 | c, v & 127, v >> 7 & 127);
	}
	void silence(int ch) override {
		const int c = devOf(ch);
		if (c < 0) return;
		Hw &h = _hw[c];
		if (h.owner != ch) return;
		send(0xb0 | c, 64, 0);
		send(0xb0 | c, 123, 0);
		if (_mapped) { h.owner = -1; return; }
		if (std::find(h.claims.begin(), h.claims.end(), ch) == h.claims.end()) h.owner = -1;
	}
	void render(int16_t *out, int frames) override {
		_buf.resize((size_t)frames * 2);
		_conv->getOutputSamples(_buf.data(), (unsigned)frames);
		_frames += frames;
		for (int i = 0; i < frames * 2; i++) out[i] = (int16_t)std::max(-32768, std::min(32767, out[i] + _buf[i]));
	}
	// mt32.drv's function 11: the mode, time and level of that entry of patch.001's reverb tables, when it changes.
	void reverb(int n) override {
		if (n < 0 || n > 10 || n == _reverbNow) return;
		_reverbNow = n;
		dataSet(_synth, 0x100001, _reverb[n], 3, true);
		LOGI("MT-32: reverb setting %d (mode %d, time %d, level %d)", n, _reverb[n][0], _reverb[n][1], _reverb[n][2]);
	}
	bool reverbState(int &mode, int &time, int &level, bool &mt32Model) override {
		if (!_synth.isReverbEnabled()) return false;
		MT32Emu::Bit8u r[3] = {};
		_synth.readMemory(0x10 << 14 | 1, 3, r);   // address 10 00 01 (7-bit bytes)
		mode = r[0] & 3; time = r[1] & 7; level = r[2] & 7; mt32Model = _synth.isMT32ReverbCompatibilityMode();
		return true;
	}
	int reverbSwitch(int prog, int key) override {
		MT32Emu::Bit8u r = 1;
		if (prog >= 0) { const int a = (prog & 127) * 8 + 6; _synth.readMemory(0x05 << 14 | (a >> 7) << 7 | (a & 127), 1, &r); }
		else if (key >= 24 && key < 88) { const int a = 0x10 + (key - 24) * 4 + 3; _synth.readMemory(0x03 << 14 | (1 + (a >> 7)) << 7 | (a & 127), 1, &r); }
		return r ? 1 : 0;
	}
	// mt32.drv reports 32 voices (the module's partials), so the interpreter shares channels out with controller 75.
	int hardwareVoices() const override { return 32; }

private:
	struct State { int program = -1, volume = 100, pan = 64, mod = 0, hold = 0, bend = 0x2000; };
	struct Hw { int owner = -1; std::vector<int> claims; };   // global channel playing on this MIDI channel
	bool _mapped = false;          // the channel map is in use (routeChannel called): _dev says where each channel plays
	std::map<int, int> _dev;

	int _hwProgram[16] = {-1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1};   // patch each part has
	int scaled(int vol) const { return vol; }   // channel volume: as the game sent it (the master is the module's)
	static constexpr uint8_t kMasterTable[16] = {0, 7, 13, 20, 27, 33, 40, 47, 53, 60, 67, 73, 80, 87, 93, 100};
	int _master = 15;
	int _queueFull = 0;
	long long _frames = 0;   // frames rendered (the MIDI log's time stamps)
	void send(int status, int a, int b) {
		static FILE *midiLog = getenv("JONES_MIDILOG") ? fopen(getenv("JONES_MIDILOG"), "w") : nullptr;   // debugging: every message the module gets
		if (midiLog) { fprintf(midiLog, "%02X %d %d %lld\n", status, a, b, (long long)_frames); fflush(midiLog); }
		// Through Munt's queue, not playMsgNow: a note-on that has to steal partials starts the old note's abort
		// ramp, and only the queue holds the new note back until the ramp ends and then plays it; playMsgNow drops
		// it (busy passages lost notes, from 11 s into the title). Stamped with the current render position, which
		// TimedSynth has already moved to the message's own sample.
		if (!_synth.playMsg((MT32Emu::Bit32u)(status | a << 8 | b << 16))) {
			if (++_queueFull % 100 == 1) LOGW("MT-32: MIDI queue full, a message was lost (%d so far)", _queueFull);
		}
	}

	// The module has 16 MIDI channels; a sound's channel N plays on channel N. A channel the interpreter gave voices to
	// (controller 75) belongs to the newest sound that asked for it; one no sound asked for goes to whichever plays first.
	// With the interpreter's channel map (SoundSystem::mapChannels), a sound channel plays on the device channel the
	// map gave it; one changing device channel has its notes stopped on the old one and its settings sent on the new.
	void routeChannel(int ch, int dev) override {
		_mapped = true;
		auto it = _dev.find(ch);
		const int old = it == _dev.end() ? -1 : it->second;
		if (old == dev) return;
		if (old >= 0 && _hw[old].owner == ch) { send(0xb0 | old, 64, 0); send(0xb0 | old, 123, 0); _hw[old].owner = -1; }
		_dev[ch] = dev;
		if (dev < 0) return;
		Hw &h = _hw[dev];
		if (h.owner >= 0 && h.owner != ch) { send(0xb0 | dev, 64, 0); send(0xb0 | dev, 123, 0); }
		takeOver(ch);
	}
	int devOf(int ch) const {
		if (!_mapped) return ch & 15;
		auto it = _dev.find(ch);
		return it == _dev.end() ? -1 : it->second;
	}
	int route(int ch) {
		if (_mapped) {
			const int c = devOf(ch);
			if (c < 0) return -1;
			if (_hw[c].owner < 0) takeOver(ch);   // shared (a don't-map or playBed channel on its own number): as sent
			return c;
		}
		Hw &h = _hw[ch & 15];
		if (h.owner == ch) return ch & 15;
		if (h.owner < 0 && h.claims.empty()) { takeOver(ch); return ch & 15; }
		return -1;
	}
	void claim(int ch, int voices) {
		Hw &h = _hw[ch & 15];
		h.claims.erase(std::remove(h.claims.begin(), h.claims.end(), ch), h.claims.end());
		if (voices > 0) h.claims.push_back(ch);
		int want = !h.claims.empty() ? h.claims.back() : h.owner == ch ? -1 : h.owner;
		if (want != h.owner) {
			if (h.owner >= 0) { send(0xb0 | (ch & 15), 64, 0); send(0xb0 | (ch & 15), 123, 0); }
			h.owner = -1;
			if (want >= 0) takeOver(want);
		}
	}
	// A channel changing hands gets the new sound's settings, as the interpreter restores them.
	void takeOver(int ch) {
		const int c = devOf(ch);
		if (c < 0) return;
		Hw &h = _hw[c];
		h.owner = ch;
		auto it = _state.find(ch);
		if (it == _state.end()) return;
		const State &st = it->second;
		sendProgram(c, st.program, st.pan);
		send(0xb0 | c, 7, scaled(st.volume));
		send(0xb0 | c, 10, st.pan);
		send(0xb0 | c, 1, st.mod);
		send(0xb0 | c, 64, st.hold);
		send(0xe0 | c, st.bend & 127, st.bend >> 7);
	}

	// mt32.drv's initialisation (function 1): patch.001 holds three 20-character display messages, 14 bytes the driver
	// skips, three 11-entry reverb tables (mode, time, level), 48 patches of 8 bytes, a timbre count and the timbres
	// (14 common bytes and four 58-byte partials each), then optionally ABCD and 48 more patches, then optionally DCBA,
	// 64 rhythm-key settings of 4 bytes and 9 bytes of partial reserve.
	void upload(const std::vector<uint8_t> &d) {
		size_t p = 0;
		auto have = [&](size_t n) { return p + n <= d.size(); };
		if (!have(107)) { LOGW("MT-32: patch.001 missing or short; the module keeps its factory sounds"); return; }
		for (int i = 0; i < 11; i++) { _reverb[i][0] = d[74 + i]; _reverb[i][1] = d[85 + i]; _reverb[i][2] = d[96 + i]; }
		dataSet(_synth, 0x200000, &d[20], 20);   // second message while loading
		p = 107;
		uint32_t pa = 0x050000;
		auto patches = [&]() {
			for (int i = 0; i < 48 && have(8); i++, p += 8) { dataSet(_synth, pa, &d[p], 8); pa = addrAdd(pa, 8); }
		};
		patches();
		int timbres = have(1) ? d[p++] : 0;
		for (int t = 0; t < timbres && have(14 + 4 * 58); t++) {
			uint32_t ta = 0x080000 | (uint32_t)(2 * t) << 8;
			dataSet(_synth, ta, &d[p], 14); ta = addrAdd(ta, 14); p += 14;
			for (int k = 0; k < 4; k++) { dataSet(_synth, ta, &d[p], 58); ta = addrAdd(ta, 58); p += 58; }
		}
		int word = have(2) ? d[p] << 8 | d[p + 1] : 0;
		if (word == 0xabcd) {
			p += 2;
			patches();
			word = have(2) ? d[p] << 8 | d[p + 1] : 0;
		}
		if (word == 0xdcba) {
			p += 2;
			uint32_t ra = 0x030110;
			for (int k = 0; k < 64 && have(4); k++, p += 4) { dataSet(_synth, ra, &d[p], 4); ra = addrAdd(ra, 4); }
			if (have(9)) dataSet(_synth, 0x100004, &d[p], 9);
		}
		dataSet(_synth, 0x200000, &d[0], 20);   // first message once loaded
		static const uint8_t kAllParts[] = {0x16, 0x16, 0x16, 0x16, 0x16, 0x16};   // the driver's fixed message at 0078 (its last byte, 0x20, is the checksum, which dataSet adds)
		dataSet(_synth, 0x52000a, kAllParts, sizeof kAllParts);
		// Master volume: the driver's table entry for the game's volume (Init sends 12 -> 80; then the game's own).
		dataSet(_synth, 0x100016, &kMasterTable[_master], 1);
		// Read the first timbre's name back from the module, to show the upload landed.
		char name[11] = {};
		if (timbres > 0) _synth.readMemory(0x08 << 14, 10, (MT32Emu::Bit8u *)name);
		LOGI("MT-32: first game timbre in the module: '%s'", name);
		LOGI("MT-32: uploaded %d timbres and the game's patches%s", timbres, word == 0xdcba ? " and rhythm setup" : "");
	}

	Reports _reports;
	MT32Emu::Synth _synth;
	MT32Emu::SampleRateConverter *_conv;
	std::vector<uint8_t> _ctlData, _pcmData;
	std::unique_ptr<MT32Emu::ArrayFile> _ctlFile, _pcmFile;
	const MT32Emu::ROMImage *_ctl = nullptr, *_pcm = nullptr;
	std::vector<MT32Emu::Bit16s> _buf;
	std::map<int, State> _state;
	Hw _hw[16];
	uint8_t _reverb[11][3] = {};
	int _reverbNow = -1;   // none sent yet, as the driver starts
};

} // namespace

Mt32Roms findMt32Roms(const std::vector<std::string> &dirs) {
	// Original MT-32 first (what Sierra wrote for), newest control ROM first; then the CM-32L.
	static const char *kCtl[] = {"MT32_CONTROL.ROM", "mt32_ctrl_1_07.rom", "mt32_ctrl_1_06.rom", "mt32_ctrl_1_05.rom",
	                             "mt32_ctrl_1_04.rom", "mt32_ctrl_bluer.rom", "mt32_ctrl_2_04.rom", "mt32_ctrl_2_06.rom",
	                             "mt32_ctrl_2_07.rom", "CM32L_CONTROL.ROM", "cm32l_ctrl_1_02.rom", "cm32l_ctrl_1_00.rom"};
	static const char *kPcmMt[] = {"MT32_PCM.ROM", "mt32_pcm.rom"};
	static const char *kPcmCm[] = {"CM32L_PCM.ROM", "cm32l_pcm.rom"};
	for (const std::string &d0 : dirs) {
		std::string d = d0.empty() || d0.back() == '/' || d0.back() == '\\' ? d0 : d0 + "/";
		for (const char *c : kCtl) {
			if (!exists(d + c)) continue;
			bool cm = (c[0] == 'C' || c[0] == 'c');
			for (const char *pc : cm ? kPcmCm : kPcmMt)
				if (exists(d + pc)) return {d + c, d + pc};
		}
	}
	return {};
}

// The control image Munt's openSynthetic takes (its SyntheticControlMap layout), written here from the MT-32's published
// MIDI implementation, not from a ROM: no built-in timbres (blank ones; the game uploads its own), the factory
// partial reserve, pans and programs, no parameter limits (the game's data is in range), and a wave table for `waves`.
// pcm: 256K samples in Munt's log format, the waves at 2K-sample boundaries.
static void syntheticImage(const std::vector<Mt32Wave> &waves, const std::vector<Mt32Timbre> &timbres, std::vector<uint8_t> &img, std::vector<int16_t> &pcm) {
	img.assign(65536, 0);
	pcm.assign(256 * 1024, 0);
	const int kBlank = 0x1000;   // a blank timbre: every partial muted
	for (int i = 0; i < 128; i++) {   // timbre banks A and B (0x0200, 0x0280): all the blank timbre
		img[0x200 + 2 * (i & 63) + (i >= 64 ? 0x80 : 0)] = kBlank & 0xff;
		img[0x200 + 2 * (i & 63) + (i >= 64 ? 0x80 : 0) + 1] = kBlank >> 8;
	}
	for (int i = 0; i < 30; i++) { img[0x300 + 2 * i] = kBlank & 0xff; img[0x300 + 2 * i + 1] = kBlank >> 8; }   // rhythm bank
	// Our own timbres in place of built-in ones (0-63 bank A, 64-127 bank B, 128-157 rhythm R01-R30), 256 bytes apart
	// from 0x1100.
	for (size_t t = 0; t < timbres.size() && t < 200; t++) {
		const Mt32Timbre &tb = timbres[t];
		if (tb.index < 0 || tb.index >= 128 + 30 || tb.data.size() != 246) continue;
		const int at = 0x1100 + 256 * (int)t;
		std::copy(tb.data.begin(), tb.data.end(), &img[at]);
		const int m = tb.index >= 128 ? 0x300 + 2 * (tb.index - 128)   // rhythm timbres R01..R30
		                              : 0x200 + 2 * (tb.index & 63) + (tb.index >= 64 ? 0x80 : 0);
		img[m] = at & 0xff;
		img[m + 1] = at >> 8;
	}
	for (int k = 0; k < 85; k++) { img[0x400 + 4 * k] = 0; img[0x400 + 4 * k + 1] = 0; img[0x400 + 4 * k + 2] = 7; img[0x400 + 4 * k + 3] = 1; }
	static const uint8_t kReserve[9] = {3, 10, 6, 4, 3, 0, 0, 0, 6};
	std::copy(kReserve, kReserve + 9, &img[0x600]);
	for (int i = 0; i < 8; i++) { img[0x610 + i] = 7; img[0x620 + i] = (uint8_t)i; }
	std::fill(&img[0x630], &img[0x6c8], 127);   // rhythm, patch, system and timbre limits: none below the MIDI range
	const char *msg = "  Jones LA synth    ";
	std::copy(msg, msg + 20, &img[0xa00]);
	std::copy(msg, msg + 20, &img[0xa20]);
	// Wave table (0x0000): position in 2K-sample blocks, length 2K << n, loop flag, pitch. Unused waves: a silent block.
	const int silent = 127;   // the last 2K block (of 128) stays zero
	for (int i = 0; i < 128; i++) { img[4 * i] = silent; img[4 * i + 1] = 0x01; img[4 * i + 2] = 0; img[4 * i + 3] = 0x50; }
	int block = 0;
	for (const Mt32Wave &w : waves) {
		if (w.number < 0 || w.number > 127 || w.samples.empty()) continue;
		int exp = 0;
		while (exp < 7 && (2048u << exp) < w.samples.size()) exp++;
		const int blocks = 1 << exp;
		if (block + blocks > silent) { LOGW("MT-32 (no ROM): no room for wave %d", w.number); continue; }
		for (size_t i = 0; i < w.samples.size() && i < (2048u << exp); i++) {
			const float a = std::fabs(w.samples[i]);
			int m = a <= 0 ? 0 : (int)std::lround(32787 + 2048 * std::log2(a));
			m = std::max(0, std::min(32767, m));
			pcm[(size_t)block * 2048 + i] = (int16_t)(m | (w.samples[i] < 0 ? 0x8000 : 0));
		}
		img[4 * w.number] = (uint8_t)block;
		img[4 * w.number + 1] = (uint8_t)(exp << 4 | (w.loop ? 0x80 : 0) | 0x01);
		img[4 * w.number + 2] = (uint8_t)(w.pitch & 0xff);
		img[4 * w.number + 3] = (uint8_t)(w.pitch >> 8);
		block += blocks;
	}
}

std::unique_ptr<Synth> makeMt32SynthNoRom(const std::vector<Mt32Wave> &waves, const std::vector<Mt32Timbre> &timbres, const std::vector<uint8_t> &patch) {
	std::vector<uint8_t> img;
	std::vector<int16_t> pcm;
	syntheticImage(waves, timbres, img, pcm);
	auto s = std::make_unique<Mt32Synth>();
	if (!s->openSynthetic(img, pcm, patch)) return nullptr;
	return s;
}

std::unique_ptr<Synth> makeMt32Synth(const Mt32Roms &roms, const std::vector<uint8_t> &patch) {
	if (roms.control.empty()) return nullptr;
	auto s = std::make_unique<Mt32Synth>();
	if (!s->open(roms, patch)) return nullptr;
	return s;
}

} // namespace jones
