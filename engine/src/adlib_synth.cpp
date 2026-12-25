// Clean-room re-implementation of the behaviour of Sierra's SCI1 AdLib driver (adl.drv, floppy and CD revisions),
// worked out from its disassembly (see NOTES.md, "AdLib music"); no driver code is used.
#include "adlib_synth.h"
#include "opl2.h"
#include <algorithm>
#include <cmath>

namespace jones {
namespace {

// OPL2 F-number per quarter semitone over one octave; block = octave - 1 (index / 48 - 1, at least 0).
const uint16_t kFnum[48] = {343, 348, 353, 358, 363, 369, 374, 379, 385, 390, 396, 402, 408, 414, 420, 426, 432, 438, 445, 451, 458, 464, 471, 478, 485, 492, 499, 506, 514, 521, 529, 536, 544, 552, 560, 568, 577, 585, 594, 602, 611, 620, 629, 638, 647, 656, 666, 676};
// Velocity (0..63) -> level curves, and the CD driver's level -> output curve.
const uint8_t kVelCd[64] = {0, 12, 13, 14, 15, 17, 18, 19, 20, 22, 23, 24, 26, 27, 28, 29, 31, 32, 33, 34, 35, 36, 37, 38, 39, 40, 41, 42, 43, 45, 45, 46, 47, 48, 49, 50, 50, 51, 52, 52, 53, 54, 54, 55, 56, 56, 57, 58, 59, 59, 59, 60, 60, 60, 61, 61, 61, 62, 62, 62, 62, 63, 63, 63};
const uint8_t kLevelCd[64] = {0, 20, 21, 22, 23, 24, 25, 26, 27, 28, 29, 30, 31, 32, 33, 33, 34, 35, 36, 37, 38, 39, 40, 41, 42, 43, 44, 45, 46, 47, 47, 48, 49, 50, 50, 51, 52, 52, 53, 54, 54, 55, 56, 56, 57, 57, 58, 58, 59, 59, 59, 60, 60, 60, 61, 61, 61, 62, 62, 62, 62, 63, 63, 63};
const uint8_t kVelFloppy[64] = {0, 16, 20, 24, 31, 38, 42, 46, 47, 50, 51, 51, 52, 53, 53, 54, 54, 55, 55, 56, 56, 56, 57, 57, 57, 58, 58, 58, 58, 58, 59, 59, 59, 59, 59, 60, 60, 60, 60, 60, 61, 61, 61, 61, 61, 62, 62, 62, 62, 62, 62, 63, 63, 63, 63, 63, 63, 63, 63, 63, 63, 63, 63, 63};

// OPL2 operator register offsets of the 9 two-operator voices: {modulator, carrier}.
const uint8_t kOpOffset[9][2] = {{0, 3}, {1, 4}, {2, 5}, {8, 11}, {9, 12}, {10, 13}, {16, 19}, {17, 20}, {18, 21}};

class SierraAdlibSynth : public Synth {
public:
	SierraAdlibSynth(const std::vector<uint8_t> &bank, bool cd, bool stereo) : _cd(cd), _stereo(stereo) {
		size_t n = std::min<size_t>(bank.size() / 28, 96);
		_bank.assign(bank.begin(), bank.begin() + n * 28);
		_count = (int)n;
		w(0x01, 0x00);
		w(0xbd, 0x00);   // melodic mode, no AM/vibrato depth
		w(0x08, 0x00);
		for (int v = 0; v < 9; v++) {
			w(0xa0 + v, 0); w(0xb0 + v, 0);
			for (int o = 0; o < 2; o++) w(0x40 + kOpOffset[v][o], 63);
		}
		for (int o = 0; o < 22; o++) if ((o & 7) < 6) w(0xe0 + o, 0);
		w(0x01, 0x20);   // waveform select on
	}

	int hardwareVoices() const override { return 9; }

	void program(int ch, int prog) override { chan(ch).prog = prog & 127; }

	void control(int ch, int cc, int val) override {
		Chan &c = chan(ch);
		switch (cc) {
		case 7:
			c.vol = val >> 1;
			for (int v = 0; v < 9; v++) if (_v[v].ch == ch && _v[v].note != kNone) update(v, _v[v].note, true);
			break;
		case 10:   // stored (one OPL2 is mono); Pro Audio's two chips: the sounding voices take the new split
			c.pan = val;
			if (_stereo) for (int v = 0; v < 9; v++) if (_v[v].ch == ch && _v[v].note != kNone) update(v, _v[v].note, true);
			break;
		case 64:
			c.sustain = val;
			// ADL.DRV (floppy, 1000:17f1) lets go of every channel's held notes
			if (!val) for (int v = 0; v < 9; v++) if ((_v[v].ch == ch || !_cd) && _v[v].held) release(v);
			break;
		case 75: setVoices(ch, val); break;
		case 123:   // (the drivers ignore controller 120); ADL.DRV's release skips held voices (1000:186c)
			for (int v = 0; v < 9; v++) if (_v[v].ch == ch && _v[v].note != kNone && (_cd || !_v[v].held)) release(v);
			break;
		default: break;
		}
	}

	void noteOff(int ch, int note) override {
		for (int v = 0; v < 9; v++) if (_v[v].ch == ch && _v[v].note == note) {
			if (chan(ch).sustain) _v[v].held = true; else release(v);
			return;
		}
	}

	void noteOn(int ch, int note, int vel) override {
		if (vel == 0) { noteOff(ch, note); return; }
		if (note < 12 || note > 107) return;
		vel >>= 1;
		for (int v = 0; v < 9; v++) if (_v[v].ch == ch && _v[v].note == note) { release(v); start(v, note, vel); return; }
		int v = allocate(ch);
		if (v >= 0) start(v, note, vel);
	}

	void pitchBend(int ch, int value) override {
		Chan &c = chan(ch);
		c.bend = value;
		int amt = value == 0x2000 ? 0 : (value > 0x2000 ? value - 0x2000 : 0x2000 - value) / (_cd ? 0xaa : 0xab);
		int dir = value == 0x2000 ? 0 : value > 0x2000 ? 1 : -1;
		for (int v = 0; v < 9; v++) if (_v[v].ch == ch) {
			_v[v].bendAmt = amt; _v[v].bendDir = dir;   // the floppy driver keeps the bend per voice
			if (_v[v].note != kNone) update(v, _v[v].note, true);
		}
	}

	// The sound system stopping a sound: every voice of the channel goes, held or not.
	void silence(int ch) override { for (int v = 0; v < 9; v++) if (_v[v].ch == ch && _v[v].note != kNone) release(v); }
	// The game's volume 0..15 (adl.drv MasterVolume, 1000:1595): part of every voice's level, sounding voices
	// refreshed. At 0 the level still rounds to a faint note, as on the card.
	bool masterVolume(int v) override {
		_master = std::max(0, std::min(15, v));
		if (_stereo) {   // proaudio.drv also sets the card's FM mixer inputs (1 and 8) from its table at 06b1, through
			// Media Vision's mixer code inside the driver: 0..100 -> 0..31 -> 13 steps -> a 6-bit gain code (sent LSB
			// first; read MSB first the codes rise 0, 1, 2, 4, 8, 16, 18 ... 61, taken here as gain / 63)
			static const int kMix[16] = {0, 7, 13, 20, 27, 33, 40, 47, 53, 60, 67, 73, 80, 87, 93, 100};
			static const int kGain[13] = {0, 1, 2, 4, 8, 16, 18, 21, 26, 32, 37, 46, 61};
			_mixGain = kGain[(kMix[_master] * 31 / 100) * 10 / 25] / 61.0;   // 1.0 at the top volume
		}
		for (int k = 0; k < 9; k++) if (_v[k].note != kNone) update(k, _v[k].note, true);
		return true;
	}

	void tick() override { for (auto &o : _v) if (o.note != kNone) o.age++; }

	void render(int16_t *out, int frames) override {
		const double step = Opl2::kRate / kSampleRate;
		int need = (int)std::floor(_pos + frames * step);
		_buf.resize(std::max(need, 1));
		_bufB.resize(std::max(need, 1));
		if (need > 0) { _opl.generate(_buf.data(), need); if (_stereo) _oplB.generate(_bufB.data(), need); }
		int used = 0;
		for (int i = 0; i < frames; i++) {
			_pos += step;
			while (_pos >= 1.0) {
				_s0 = _s1; _t0 = _t1;
				if (used < need) { _s1 = _buf[used]; _t1 = _stereo ? _bufB[used] : _s1; used++; }
				_pos -= 1.0;
			}
			// Pro Audio: each chip gets about half of a centred note, so its output is raised 6.8 dB to sound as loud
			// as one AdLib chip at the top volume (the card's own output level is not known)
			const double g = _stereo ? 11400.0 * _mixGain : 5200.0;
			const int l = (int)((_s0 + (_s1 - _s0) * _pos) * g);
			const int r = (int)((_t0 + (_t1 - _t0) * _pos) * g);
			out[2 * i] = (int16_t)std::max(-32768, std::min(32767, out[2 * i] + l));
			out[2 * i + 1] = (int16_t)std::max(-32768, std::min(32767, out[2 * i + 1] + r));
		}
	}

private:
	static constexpr int kNone = 0xff;
	struct Chan { int prog = 0, vol = 63, pan = 64, sustain = 0, pending = 0, last = 0, bend = 0x2000; };
	struct Voice {
		int ch = kNone, note = kNone, vel = 0, loaded = kNone;
		bool held = false;
		uint16_t age = 0;
		int bendAmt = 0, bendDir = 0;
		bool additive = false;           // both operators sound (connection bit set)
		int kslC = 0, tlC = 63, kslM = 0, tlM = 63;
	};
	bool _cd;
	bool _stereo;   // Pro Audio Spectrum: chip A (left) and chip B (right), as proaudio.drv drives them
	std::vector<uint8_t> _bank;
	int _count = 0;
	std::vector<Chan> _ch;
	Voice _v[9];
	int _master = 15;
	bool _enabled = true;
	Opl2 _opl, _oplB;
	std::vector<float> _buf, _bufB;
	double _pos = 0;
	float _s0 = 0, _s1 = 0, _t0 = 0, _t1 = 0;
	double _mixGain = 1.0;   // Pro Audio's FM mixer level (1.0 elsewhere)

	Chan &chan(int ch) { if ((int)_ch.size() <= ch) _ch.resize(ch + 1); return _ch[ch]; }

	// A free voice of the channel round robin from the last one used, else its oldest sounding one.
	int allocate(int ch) {
		Chan &c = chan(ch);
		int i = c.last, best = -1;
		uint16_t bestAge = 0;
		bool last = false;
		while (!last) {
			if (++i == 9) i = 0;
			if (i == c.last) last = true;
			if (_v[i].ch != ch) continue;
			if (_v[i].note == kNone) { c.last = i; return i; }
			if (_v[i].age >= bestAge) { bestAge = _v[i].age; best = i; }
		}
		if (bestAge == 0) return -1;
		release(best);
		c.last = best;
		return best;
	}

	void start(int v, int note, int vel) {
		Voice &o = _v[v];
		o.age = 0;
		int prog = chan(o.ch).prog;
		if (prog != o.loaded && _enabled) { o.loaded = prog; loadPatch(v, prog); }
		o.vel = vel;
		update(v, note, true);
	}

	void release(int v) {
		Voice &o = _v[v];
		o.held = false;
		update(v, o.note, false);
		o.note = kNone;
		o.age = 0;
	}

	// Instrument: two operators of 13 bytes {ksl, mult, feedback, attack, sustain level, sustain (EG type),
	// decay, release, output level, AM, vibrato, KSR, connection}, then the two waveforms.
	void loadPatch(int v, int prog) {
		static const uint8_t kZero[28] = {};   // past the bank the drivers read their zeroed patch space: silent
		const uint8_t *p = prog < _count ? &_bank[prog * 28] : kZero;
		Voice &o = _v[v];
		o.additive = p[12] == 0;
		o.kslM = p[0]; o.tlM = 63 - (p[8] & 63);
		o.kslC = p[13]; o.tlC = 63 - (p[21] & 63);
		for (int k = 0; k < 2; k++) {
			const uint8_t *d = p + k * 13;
			int r = kOpOffset[v][k];
			w(0x40 + r, ((d[0] & 3) << 6) | (d[8] & 63));
			if (k == 0) w(0xc0 + v, ((d[2] & 7) << 1) | (d[12] == 0 ? 1 : 0));
			w(0x60 + r, ((d[3] & 15) << 4) | (d[6] & 15));
			w(0x80 + r, ((d[4] & 15) << 4) | (d[7] & 15));
			w(0x20 + r, (d[9] ? 0x80 : 0) | (d[10] ? 0x40 : 0) | (d[5] ? 0x20 : 0) | (d[11] ? 0x10 : 0) | (d[1] & 15));
			w(0xe0 + r, p[26 + k] & 3);
		}
	}

	// Pitch (with key on/off) and level for one voice, as the drivers' note routine does it.
	void update(int v, int note, bool keyOn) {
		Voice &o = _v[v];
		o.note = note;
		if (note == kNone) return;
		int idx = note * 4, amt, dir;
		if (_cd) {
			int b = chan(o.ch).bend;
			amt = b == 0x2000 ? 0 : (b > 0x2000 ? b - 0x2000 : 0x2000 - b) / 0xaa;
			dir = b > 0x2000 ? 1 : -1;
		} else { amt = o.bendAmt; dir = o.bendDir; }
		if (amt) idx += dir > 0 ? amt : -amt;
		if (idx < 0 || idx >= 0x1fc) return;   // out of the table: the drivers leave the voice alone
		int fnum = kFnum[idx % 48], block = std::max(0, idx / 48 - 1);
		w(0xa0 + v, fnum & 0xff);
		w(0xb0 + v, (keyOn ? 0x20 : 0) | (block << 2) | (fnum >> 8));
		// level 0..63 from channel volume, velocity curve and master volume
		int a = ((chan(o.ch).vol + 1) * ((_cd ? kVelCd : kVelFloppy)[o.vel & 63] + 1)) >> 6;
		a = (a * (_master + 1)) >> 4;
		if (_cd) { if (a) a--; }
		else { a--; if (a < 0 || a > 63) a = 0; }
		if (!_enabled) a = 0;
		if (_stereo) {   // proaudio.drv (WriteVoiceLevel 1000:1a07): the left chip loses pan/2, the right (127-pan)/2, of 63
			const int pan = chan(o.ch).pan & 127;
			level(_opl, v, o, kLevelCd[std::max(0, a - a * (pan >> 1) / 63)]);
			level(_oplB, v, o, kLevelCd[std::max(0, a - a * ((127 - pan) >> 1) / 63)]);
			return;
		}
		const int lvl = _cd ? kLevelCd[a] : a;
		level(_opl, v, o, lvl);
	}

	void level(Opl2 &chip, int v, const Voice &o, int lvl) {
		chip.write(0x40 + kOpOffset[v][1], (o.kslC << 6) | (63 - lvl * o.tlC / 63));
		if (o.additive) chip.write(0x40 + kOpOffset[v][0], (o.kslM << 6) | (63 - lvl * o.tlM / 63));
	}
	void w(int reg, int val) { _opl.write(reg, val); if (_stereo) _oplB.write(reg, val); }

	// Controller 75: voices for this channel; what cannot be given waits as pending.
	void setVoices(int ch, int n) {
		int have = chan(ch).pending;
		for (auto &o : _v) if (o.ch == ch) have++;
		if (have == n) return;
		if (have < n) addVoices(ch, n - have);
		else { removeVoices(ch, have - n); redistribute(); }
	}

	void addVoices(int ch, int n) {
		for (int v = 0; v < 9 && n > 0; v++) if (_v[v].ch == kNone) { _v[v].ch = ch; n--; }
		chan(ch).pending += n;
	}

	void removeVoices(int ch, int n) {
		Chan &c = chan(ch);
		if (c.pending >= n) { c.pending -= n; return; }
		n -= c.pending;
		c.pending = 0;
		for (int v = 0; v < 9 && n > 0; v++) if (_v[v].ch == ch && _v[v].note == kNone) { _v[v].ch = kNone; n--; }
		for (int v = 0; v < 9 && n > 0; v++) if (_v[v].ch == ch) { release(v); _v[v].ch = kNone; n--; }
	}

	void redistribute() {
		int free = 0;
		for (auto &o : _v) if (o.ch == kNone) free++;
		for (int ch = 0; ch < (int)_ch.size() && free > 0; ch++) {
			int want = _ch[ch].pending;
			if (!want) continue;
			if (want < free) { free -= want; _ch[ch].pending = 0; addVoices(ch, want); }
			else { _ch[ch].pending = want - free; addVoices(ch, free); return; }
		}
	}
};

} // namespace

std::unique_ptr<Synth> makeAdlibSynth(const std::vector<uint8_t> &bank, bool cdDriver, bool stereo) {
	if (bank.size() < 28) return nullptr;
	return std::make_unique<SierraAdlibSynth>(bank, cdDriver || stereo, stereo);   // proaudio.drv exists only in the CD revision
}

} // namespace jones
