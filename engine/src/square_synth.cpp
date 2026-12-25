// Clean-room re-implementation of the behaviour of Sierra's SCI1 CMS and Tandy/PS/1 music drivers,
// worked out from their disassembly (see NOTES.md, "CMS and Tandy music"); no driver code is used.
#include "square_synth.h"
#include <algorithm>
#include <cmath>

namespace jones {
namespace {

// SAA1099 frequency register per quarter semitone, A at octave 0 first (the CMS driver table).
const uint8_t kCmsFreq[48] = {
	3, 10, 17, 24, 31, 38, 46, 51, 58, 64, 71, 77, 83, 89, 95, 101,
	107, 113, 119, 124, 130, 135, 141, 146, 151, 156, 162, 167, 172, 177, 182, 186,
	191, 196, 200, 205, 209, 213, 217, 222, 226, 230, 234, 238, 242, 246, 250, 253};
// Note velocity (vel >> 3) -> 4-bit level, shared by the CMS and Tandy drivers.
const uint8_t kVelLevel[16] = {1, 3, 6, 8, 9, 10, 11, 12, 12, 13, 13, 14, 14, 14, 15, 15};
// SN76496 tone divisor per quarter semitone from A2 (the Tandy / PS/1 driver table).
const uint16_t kSnDivisor[297] = {
	1017, 1002, 988, 974, 960, 946, 932, 919, 906, 893, 880, 867, 855, 843, 831, 819,
	807, 795, 784, 773, 762, 751, 740, 729, 719, 709, 698, 688, 679, 669, 659, 650,
	640, 631, 622, 613, 605, 596, 587, 579, 571, 562, 554, 546, 539, 531, 523, 516,
	508, 501, 494, 487, 480, 473, 466, 459, 453, 446, 440, 434, 427, 421, 415, 409,
	403, 398, 392, 386, 381, 375, 370, 365, 359, 354, 349, 344, 339, 334, 330, 325,
	320, 316, 311, 307, 302, 298, 294, 289, 285, 281, 277, 273, 269, 265, 262, 258,
	254, 250, 247, 243, 240, 236, 233, 230, 226, 223, 220, 217, 214, 211, 208, 205,
	202, 199, 196, 193, 190, 188, 185, 182, 180, 177, 175, 172, 170, 167, 165, 162,
	160, 158, 156, 153, 151, 149, 147, 145, 143, 141, 139, 137, 135, 133, 131, 129,
	127, 125, 123, 122, 120, 118, 116, 115, 113, 112, 110, 108, 107, 105, 104, 102,
	101, 99, 98, 97, 95, 94, 92, 91, 90, 89, 87, 86, 85, 84, 82, 81,
	80, 79, 78, 77, 76, 74, 73, 72, 71, 70, 69, 68, 67, 66, 65, 64,
	63, 63, 62, 61, 60, 59, 58, 57, 57, 56, 55, 54, 53, 53, 52, 51,
	50, 50, 49, 48, 48, 47, 46, 46, 45, 44, 44, 43, 42, 42, 41, 41,
	40, 39, 39, 38, 38, 37, 37, 36, 36, 35, 35, 34, 34, 33, 33, 32,
	32, 31, 31, 30, 30, 30, 29, 29, 28, 28, 27, 27, 27, 26, 26, 26,
	25, 25, 24, 24, 24, 23, 23, 23, 22, 22, 22, 21, 21, 21, 21, 20,
	20, 20, 19, 19, 19, 19, 18, 18, 18, 18, 17, 17, 17, 17, 16, 16,
	16, 16, 15, 15, 15, 15, 15, 14, 14};

// std.drv pitch table (CD revision): one entry per quarter semitone from note 24 (C1) to note 119; the timer
// divisor is 1331000 / entry. The floppy revision's table is this one 8 entries (two semitones) lower, so its music
// plays two semitones flat (SpeakerSynth copies that for the floppy release's music).
const uint16_t kSpeakerPitch[381] = {
	37, 37, 38, 38, 39, 39, 40, 41, 41, 42, 42, 43, 44, 44, 45, 46,
	46, 47, 48, 48, 49, 50, 50, 51, 52, 53, 53, 54, 55, 56, 57, 57,
	58, 59, 60, 61, 62, 63, 63, 64, 65, 66, 67, 68, 69, 70, 71, 72,
	73, 74, 76, 77, 78, 79, 80, 81, 82, 84, 85, 86, 87, 89, 90, 91,
	92, 94, 95, 97, 98, 99, 101, 102, 104, 105, 107, 108, 110, 112, 113, 115,
	116, 118, 120, 122, 123, 125, 127, 129, 131, 133, 135, 137, 139, 141, 143, 145,
	147, 149, 151, 153, 156, 158, 160, 162, 165, 167, 170, 172, 175, 177, 180, 182,
	185, 188, 190, 193, 196, 199, 202, 205, 208, 211, 214, 217, 220, 223, 226, 230,
	233, 236, 240, 243, 247, 250, 254, 258, 262, 265, 269, 273, 277, 281, 285, 289,
	294, 298, 302, 307, 311, 316, 320, 325, 330, 334, 339, 344, 349, 354, 359, 365,
	370, 375, 381, 386, 392, 398, 403, 409, 415, 421, 427, 434, 440, 446, 453, 459,
	466, 473, 480, 487, 494, 501, 508, 516, 523, 531, 539, 546, 554, 562, 571, 579,
	587, 596, 604, 613, 622, 631, 640, 650, 659, 669, 679, 688, 698, 709, 719, 729,
	740, 751, 762, 773, 784, 795, 807, 819, 831, 843, 855, 867, 880, 893, 906, 919,
	932, 946, 960, 974, 988, 1002, 1017, 1031, 1046, 1062, 1077, 1093, 1109, 1125, 1141, 1158,
	1175, 1192, 1209, 1227, 1244, 1263, 1281, 1300, 1318, 1338, 1357, 1377, 1397, 1417, 1438, 1459,
	1480, 1501, 1523, 1545, 1568, 1591, 1614, 1637, 1661, 1685, 1710, 1735, 1760, 1786, 1812, 1838,
	1865, 1892, 1919, 1947, 1975, 2004, 2033, 2063, 2093, 2123, 2154, 2186, 2217, 2250, 2282, 2316,
	2349, 2383, 2418, 2453, 2489, 2525, 2562, 2599, 2637, 2675, 2714, 2754, 2794, 2834, 2876, 2917,
	2960, 3003, 3047, 3091, 3136, 3182, 3228, 3275, 3322, 3371, 3420, 3469, 3520, 3571, 3623, 3676,
	3729, 3783, 3839, 3894, 3951, 4008, 4067, 4126, 4186, 4247, 4309, 4371, 4435, 4499, 4565, 4631,
	4699, 4767, 4836, 4907, 4978, 5050, 5124, 5198, 5274, 5351, 5429, 5507, 5588, 5669, 5751, 5835,
	5920, 6006, 6093, 6182, 6272, 6363, 6456, 6550, 6645, 6741, 6840, 6939, 7040, 7142, 7246, 7352,
	7459, 7567, 7677, 7789, 7902, 8016, 8134, 8252, 8372, 8494, 8618, 8742, 8870};

// ---------------------------------------------------------------------------------------------
// Chips

// Average of a unipolar square wave (1 for the first half of each period, 0 for the second) over
// [phase, phase + step), with phase in periods: a box filter, so high notes do not alias.
static float squareAvg(double phase, double step) {
	auto g = [](double x) {       // integral of the bipolar square from 0 to x, periodic
		double f = x - std::floor(x);
		return f < 0.5 ? f : 1.0 - f;
	};
	if (step <= 0) return phase - std::floor(phase) < 0.5 ? 1.0f : 0.0f;
	double bip = (g(phase + step) - g(phase)) / step;   // -1..1
	return (float)(0.5 + 0.5 * bip);
}

// Output stage of the sound cards: a capacitor-coupled output, i.e. a first-order high-pass near 16 Hz.
struct DcBlock {
	float x1 = 0, y1 = 0;
	float run(float x) { float y = x - x1 + 0.9977f * y1; x1 = x; y1 = y; return y; }
};

// Philips SAA1099: 6 square-wave voices with 4-bit left/right amplitude, 8-bit frequency and
// 3-bit octave. Noise generators and envelope generators are not used by the SCI driver.
class Saa1099 {
public:
	static constexpr double kClock = 7159090.0;   // CMS / Game Blaster crystal
	void write(int reg, int val) {
		reg &= 0x1f; val &= 0xff;
		_reg[reg] = (uint8_t)val;
		if (reg == 0x1c && (val & 2)) for (auto &p : _phase) p = 0;   // sync/reset
	}
	// Adds this chip's output (0..6 per side, unipolar) into l/r for one output sample.
	void sample(float &l, float &r) {
		if (!(_reg[0x1c] & 1)) return;
		for (int v = 0; v < 6; v++) {
			int amp = _reg[v];
			bool en = _reg[0x14] & (1 << v);
			int oct = (_reg[0x10 + v / 2] >> ((v & 1) * 4)) & 7;
			double f = kClock / 512.0 * (double)(1 << oct) / (511.0 - _reg[0x08 + v]);
			double step = f / kSampleRate;
			float s = en ? squareAvg(_phase[v], step) : 0.0f;
			_phase[v] += step;
			if (_phase[v] >= 1024.0) _phase[v] -= std::floor(_phase[v]);
			l += s * (amp & 15) / 15.0f;
			r += s * (amp >> 4) / 15.0f;
		}
	}
private:
	uint8_t _reg[32] = {};
	double _phase[6] = {};
};

// Texas Instruments SN76496 (Tandy 1000, IBM PS/1 audio card): three square-wave tone channels
// with 10-bit dividers and 4-bit attenuation in 2 dB steps. The noise channel is not used by the driver.
class Sn76496 {
public:
	static constexpr double kClock = 3579545.0;
	Sn76496() { for (int i = 0; i < 4; i++) _att[i] = 15; }
	void write(int val) {
		val &= 0xff;
		if (val & 0x80) {
			_latch = (val >> 5) & 3;
			bool vol = val & 0x10;
			_latchVol = vol;
			if (vol) _att[_latch] = val & 15;
			else if (_latch < 3) _div[_latch] = (_div[_latch] & 0x3f0) | (val & 15);
		} else if (_latchVol) {
			_att[_latch] = val & 15;
		} else if (_latch < 3) {
			_div[_latch] = (_div[_latch] & 15) | ((val & 0x3f) << 4);
		}
	}
	float sample() {
		float out = 0;
		for (int c = 0; c < 3; c++) {
			int d = _div[c] ? _div[c] : 1024;
			double step = kClock / 32.0 / d / kSampleRate;
			float s = _att[c] < 15 ? squareAvg(_phase[c], step) : 0.0f;
			_phase[c] += step;
			if (_phase[c] >= 1024.0) _phase[c] -= std::floor(_phase[c]);
			out += s * kLevel[_att[c]];
		}
		return out;
	}
private:
	static constexpr float kLevel[16] = {1.0f, 0.794f, 0.631f, 0.501f, 0.398f, 0.316f, 0.251f, 0.200f,
	                                     0.158f, 0.126f, 0.100f, 0.079f, 0.063f, 0.050f, 0.040f, 0.0f};
	int _div[3] = {}, _att[4];
	int _latch = 0; bool _latchVol = false;
	double _phase[3] = {};
};

// ---------------------------------------------------------------------------------------------
// The SCI1 driver logic shared by cms.drv and tandy3v.drv / ibmps1.drv. Channel ids are the sound
// system's global ones (sound slot * 16 + MIDI channel); the original keeps 16.

class SierraSquareSynth : public Synth {
public:
	SierraSquareSynth(int voices, std::vector<uint8_t> patch, bool cd) : _nv(voices), _patch(std::move(patch)), _cd(cd) {}

	int hardwareVoices() const override { return _nv; }

	void program(int ch, int prog) override { chan(ch).prog = prog & 127; }

	void control(int ch, int cc, int val) override {
		Chan &c = chan(ch);
		switch (cc) {
		case 7: c.vol = val == 0 ? 0 : std::max(1, val >> 3); break;
		case 10: c.pan = val; break;
		case 64: sustain(ch, val); break;
		case 75: setVoices(ch, val); break;
		case 123:   // (the drivers ignore controller 120)
			for (int v = 0; v < _nv; v++) if (_v[v].ch == ch && _v[v].note != kNone) voiceOff(v);
			break;
		default: break;
		}
	}

	void noteOff(int ch, int note) override {
		for (int v = 0; v < _nv; v++) if (_v[v].ch == ch && _v[v].note == note) {
			if (chan(ch).sustain) _v[v].sustained = true; else _v[v].released = true;
			return;
		}
	}

	void noteOn(int ch, int note, int vel) override {
		if (note < 0x15 || note > 0x74) return;
		if (vel == 0) { noteOff(ch, note); return; }
		for (int v = 0; v < _nv; v++) if (_v[v].ch == ch && _v[v].note == note) {
			_v[v].sustained = false;
			voiceOff(v);
			start(v, note, vel);
			return;
		}
		int v = allocate(ch);
		if (v >= 0) start(v, note, vel);
	}

	void pitchBend(int ch, int value) override {
		Chan &c = chan(ch);
		c.bendUp = value > 0x2000;
		c.bendAmt = value == 0x2000 ? 0 : (c.bendUp ? value - 0x2000 : 0x2000 - value) / 0xaa;
		for (int v = 0; v < _nv; v++) if (_v[v].ch == ch && _v[v].note != kNone) setFreq(v);
	}

	void silence(int ch) override {
		for (int v = 0; v < _nv; v++) if (_v[v].ch == ch && _v[v].note != kNone) voiceOff(v);
	}

	// The driver's 60 Hz service routine: voice ages and envelopes.
	void tick() override {
		for (int v = 0; v < _nv; v++) {
			Voice &o = _v[v];
			if (o.note == kNone) continue;
			o.age++;
			if (o.released) o.relAge++;
			envelope(v);
			writeAmp(v);
		}
	}

protected:
	static constexpr int kNone = 0xff;
	struct Chan { int prog = 0, vol = 15, pan = 64, sustain = 0, pending = 0, last = 0, bendAmt = 0; bool bendUp = false; };
	struct Voice {
		int ch = kNone, note = kNone;
		bool sustained = true, released = false;   // the drivers load with every voice marked sustained (FF)
		uint16_t age = 0, relAge = 0;
		int env = 0, envPos = 0, envCount = 0, envLevel = 0, velLevel = 0;
	};
	int _nv;
	Voice _v[12];
	std::vector<uint8_t> _patch;
	std::vector<Chan> _ch;
	int _master = 15;
	bool _enabled = true;
	bool _cd;   // follow the CD driver revision (else the floppy one's quirks)

	Chan &chan(int ch) { if ((int)_ch.size() <= ch) _ch.resize(ch + 1); return _ch[ch]; }

	virtual void setFreq(int v) = 0;
	virtual void writeLevel(int v, int level, int pan) = 0;

	// Driver's voice priority for stealing: released voices by time since release (above any held
	// one), others by time since note on.
	uint16_t stealAge(int v) const { return _v[v].relAge ? (uint16_t)(0x8000 + _v[v].relAge) : _v[v].age; }

	// Next voice of this channel, round robin from the last one used: a free one at once,
	// otherwise the oldest playing one (none when every candidate has age 0).
	int allocate(int ch) {
		Chan &c = chan(ch);
		int i = c.last, best = -1;
		uint16_t bestAge = 0;
		bool last = false;
		while (!last) {
			if (++i == _nv) i = 0;
			if (i == c.last) last = true;
			if (_v[i].ch != ch) continue;
			if (_v[i].note == kNone) { c.last = i; return i; }
			uint16_t a = stealAge(i);
			if (a >= bestAge) { bestAge = a; best = i; }
		}
		if (bestAge == 0) return -1;
		_v[best].sustained = false;
		voiceOff(best);
		c.last = best;
		return best;
	}

	void start(int v, int note, int vel) {
		Voice &o = _v[v];
		o.note = note;
		o.released = false;
		o.envPos = 0; o.envCount = 0;
		o.age = 0; o.relAge = 0;
		int prog = chan(o.ch).prog;
		o.env = _patch[prog * 2] | (_patch[prog * 2 + 1] << 8);
		o.velLevel = kVelLevel[(vel >> 3) & 15];
		setFreq(v);
	}

	void voiceOff(int v) {
		Voice &o = _v[v];
		o.velLevel = 0; o.note = kNone; o.sustained = false; o.released = false;
		o.envPos = 0; o.envCount = 0; o.envLevel = 0; o.age = 0; o.relAge = 0;
		writeAmp(v);
	}

	void sustain(int ch, int val) {
		chan(ch).sustain = val;
		if (val) return;
		// the floppy drivers (TANDY3V.DRV 0b9f, CMS) skip the owner check: every channel's held notes are let go
		for (int v = 0; v < _nv; v++) if ((_v[v].ch == ch || !_cd) && _v[v].sustained) { _v[v].sustained = false; _v[v].released = true; }
	}

	// Envelope step: {level, ticks} pairs from patch.101; ticks 0xFE holds until note off, level 0xFF ends the note.
	void envelope(int v) {
		Voice &o = _v[v];
		if (o.envCount) {
			if (o.envCount != 0xfe) { o.envCount--; return; }
			if (!o.released) return;
			o.envCount = 0;
		}
		size_t p = (size_t)o.env + o.envPos;
		int level = p < _patch.size() ? _patch[p] : 0xff;
		int ticks = p + 1 < _patch.size() ? _patch[p + 1] : 0;
		if (level == 0xff) {
			int pos = o.envPos;
			voiceOff(v);
			o.envPos = pos; o.envCount = 0; o.envLevel = 0;
			return;
		}
		o.envPos += 2;
		o.envCount = ticks;
		o.envLevel = level;
	}

	// velocity level x channel volume x envelope x master volume, each on a 0..15 scale.
	void writeAmp(int v) {
		Voice &o = _v[v];
		int a = 0, pan = 64;
		if (o.ch != kNone) {
			Chan &c = chan(o.ch);
			pan = c.pan;
			if (c.vol && o.velLevel) {
				a = o.velLevel * c.vol / 15;
				if (!o.envLevel) a = 0;
				else {
					a = a * o.envLevel / 15;
					if (!_master) a = 0;
					else { a = a * _master / 15; if (!a) a = 1; }
				}
			}
		}
		if (!_enabled) a = 0;
		writeLevel(v, a, pan);
	}

	// Controller 75: the number of voices this channel may use. Requests that cannot be met wait
	// as "pending" until voices come free.
	void setVoices(int ch, int n) {
		int have = 0;
		for (int v = 0; v < _nv; v++) if (_v[v].ch == ch) have++;
		have += chan(ch).pending;
		if (have == n) return;
		if (have < n) addVoices(ch, n - have);
		else { removeVoices(ch, have - n); redistribute(); }
	}

	void addVoices(int ch, int n) {
		for (int v = 0; v < _nv && n > 0; v++) if (_v[v].ch == kNone) {
			_v[v].ch = ch;
			if (_v[v].note != kNone) voiceOff(v);
			n--;
		}
		chan(ch).pending += n;
	}

	void removeVoices(int ch, int n) {
		Chan &c = chan(ch);
		if (c.pending >= n) { c.pending -= n; return; }
		n -= c.pending;
		c.pending = 0;
		for (int v = 0; v < _nv && n > 0; v++) if (_v[v].ch == ch && _v[v].note == kNone) { _v[v].ch = kNone; n--; }
		while (n > 0) {
			int pick = -1; uint16_t best = 0;
			// the floppy drivers never keep the best age found (TANDY3V.DRV 0b5d): the channel's last voice goes
			for (int v = 0; v < _nv; v++) if (_v[v].ch == ch) { uint16_t a = _cd ? stealAge(v) : 0; if (pick < 0 || a >= best) { best = a; pick = v; } }
			if (pick < 0) break;
			voiceOff(pick);
			_v[pick].ch = kNone;
			n--;
		}
	}

	void redistribute() {
		int free = 0;
		for (int v = 0; v < _nv; v++) if (_v[v].ch == kNone) free++;
		for (int ch = 0; ch < (int)_ch.size() && free > 0; ch++) {
			int want = _ch[ch].pending;
			if (!want) continue;
			if (want < free) { free -= want; _ch[ch].pending = 0; addVoices(ch, want); }
			else { _ch[ch].pending = want - free; addVoices(ch, free); return; }
		}
	}

	// Pitch with bend as an index in quarter semitones.
	int bentIndex(int base, const Chan &c, int top) const {
		if (!c.bendAmt) return base;
		if (!c.bendUp) return base >= c.bendAmt ? base - c.bendAmt : 0;
		return c.bendAmt < top + 1 - base ? base + c.bendAmt : top;
	}
};

class CmsSynth : public SierraSquareSynth {
public:
	CmsSynth(std::vector<uint8_t> patch, bool cd) : SierraSquareSynth(12, std::move(patch), cd) {
		for (int chip = 0; chip < 2; chip++) {
			for (int r = 0; r < 0x1f; r++) write(chip, r, 0);
			write(chip, 0x14, 0xff);   // all frequency outputs on
			write(chip, 0x1c, 0x01);   // sound on
		}
	}
	void render(int16_t *out, int frames) override {
		for (int f = 0; f < frames; f++) {
			float l = 0, r = 0;
			_chip[0].sample(l, r);
			_chip[1].sample(l, r);
			l = _dcL.run(l); r = _dcR.run(r);
			out[2 * f] = clip(out[2 * f] + l * kGain);
			out[2 * f + 1] = clip(out[2 * f + 1] + r * kGain);
		}
	}
private:
	static constexpr float kGain = 6800.0f;
	Saa1099 _chip[2];
	uint8_t _octave[2][3] = {};   // shadow of the write-only octave registers
	DcBlock _dcL, _dcR;
	static int16_t clip(float s) { return (int16_t)std::max(-32768.0f, std::min(32767.0f, s)); }
	void write(int chip, int reg, int val) {
		if (reg >= 0x10 && reg <= 0x12) _octave[chip][reg - 0x10] = (uint8_t)val;
		_chip[chip].write(reg, val);
	}
	void setFreq(int v) override {
		const Voice &o = _v[v];
		int note = std::max(0x15, std::min(0x74, o.note));
		int idx = bentIndex((note - 0x15) * 4, chan(o.ch), 0x17f);
		int chip = v / 6, cv = v % 6;
		write(chip, 0x08 + cv, kCmsFreq[idx % 48]);
		int oct = idx / 48, reg = cv / 2;
		int cur = _octave[chip][reg];
		write(chip, 0x10 + reg, (cv & 1) ? ((cur & 0x0f) | (oct << 4)) : ((cur & 0xf0) | oct));
	}
	void writeLevel(int v, int a, int pan) override {
		int left = a, right = a, p = pan >> 2;
		if (p >= 16) left = a * (31 - p) / 15;
		else right = a * p / 15;
		write(v / 6, v % 6, a ? ((right << 4) | left) : 0);
	}
};

class TandySynth : public SierraSquareSynth {
public:
	TandySynth(std::vector<uint8_t> patch, bool ps1, bool cd) : SierraSquareSynth(3, std::move(patch), cd), _ps1(ps1) {
		for (int v = 0; v < 4; v++) _chip.write(0x90 | (v << 5) | 15);
	}
	void render(int16_t *out, int frames) override {
		for (int f = 0; f < frames; f++) {
			float s = _dc.run(_chip.sample()) * kGain;
			out[2 * f] = clip(out[2 * f] + s);
			out[2 * f + 1] = clip(out[2 * f + 1] + s);
		}
	}
private:
	static constexpr float kGain = 17000.0f;
	Sn76496 _chip;
	DcBlock _dc;
	static int16_t clip(float s) { return (int16_t)std::max(-32768.0f, std::min(32767.0f, s)); }
	void setFreq(int v) override {
		const Voice &o = _v[v];
		int note = o.note;
		while (note < 0x2d) note += 12;
		while (note > 0x77) note -= 12;
		int idx = bentIndex((note - 0x2d) * 4, chan(o.ch), 0x1af);
		idx = std::min(idx, 296);   // the driver reads past its table above this
		int d = kSnDivisor[idx];
		_chip.write(0x80 | (v << 5) | (d & 15));
		_chip.write((d >> 4) & 0x3f);
	}
	// ibmps1.drv (WriteVoiceAttenuation, 1000:0e87) passes the level through its table at 0297 first: full level is
	// -10 dB and fades are about 2/3 as steep.
	static constexpr uint8_t kPs1Level[16] = {0, 1, 2, 2, 3, 4, 4, 5, 6, 6, 7, 8, 8, 9, 10, 10};
	bool _ps1;
	void writeLevel(int v, int a, int) override {
		if (_ps1) a = kPs1Level[std::max(0, std::min(15, a))];
		_chip.write(0x90 | (v << 5) | (15 - a));
	}
};

// PC speaker, as Sierra's std.drv drives it: one tone on PIT channel 2, owned by one channel at a time (the one
// controller 75 gives the voice to), no velocity and no envelope; volume only switches it off.
class SpeakerSynth : public Synth {
public:
	explicit SpeakerSynth(bool cd) : _cd(cd) {}
	int hardwareVoices() const override { return 1; }
	void program(int, int) override {}
	void control(int ch, int cc, int val) override {
		switch (cc) {
		case 123: stop(); break;                        // from any channel
		case 75:
			if (val) { if (_owner != ch) { stop(); _owner = ch; } }
			else if (_owner == ch) { stop(); _owner = -1; }
			break;
		case 78:                                         // play this note now
			if (val != 0xff && _owner == ch) { stop(); start(val); }
			break;
		case 7:                                          // from any channel: 0 silences, anything else allows sound
			_volOn = val != 0;
			if (!val) stop();
			break;
		default: break;
		}
	}
	void noteOn(int ch, int key, int vel) override {
		if (vel == 0) { noteOff(ch, key); return; }      // the interpreter turns these into note offs
		if (_owner != ch || key == 0) return;
		stop();
		start(key);
	}
	void noteOff(int, int key) override { if (_note == key) stop(); }   // the driver does not check the channel
	void pitchBend(int ch, int value) override {
		if (_owner != ch) return;
		value &= ~0x7f;                                  // std.drv (1000:042d) keeps only the high 7 bits: MSB x 128
		_bendUp = value > 0x2000;
		_bend = value == 0x2000 ? 0 : (_bendUp ? value - 0x2000 : 0x2000 - value) / 0xab;
		if (_note) start(_note);                         // retune the sounding note
	}
	void silence(int ch) override { if (_owner == ch) stop(); }
	void render(int16_t *out, int frames) override {
		for (int i = 0; i < frames; i++) {
			float s = 0;
			if (_freq > 0) {
				double step = _freq / kSampleRate;
				s = squareAvg(_phase, step);
				_phase += step;
				_phase -= std::floor(_phase);
			}
			int v = (int)(_dc.run(s) * kGain);
			out[2 * i] = (int16_t)std::max(-32768, std::min(32767, out[2 * i] + v));
			out[2 * i + 1] = (int16_t)std::max(-32768, std::min(32767, out[2 * i + 1] + v));
		}
	}
private:
	static constexpr float kGain = 9000.0f;
	int _owner = -1, _note = 0, _bend = 0;
	bool _bendUp = false, _volOn = true, _cd;
	double _freq = 0, _phase = 0;
	DcBlock _dc;
	void stop() { _note = 0; _freq = 0; }
	void start(int note) {
		if (note < 24 || note > 119) return;
		_note = note;
		int idx = (note - 24) * 4;
		if (_bend) {
			idx += _bendUp ? _bend : -_bend;
			if (idx < 24 || idx > 0x1dc) return;        // the driver's own limits (low bent notes are dropped)
		}
		if (idx >= 381) return;                          // past the table (the driver would read its own variables)
		if (!_volOn) return;
		// STD.DRV (floppy) holds true note pitches but divides by the CD's 1331000, so it plays about two semitones
		// flat: its table is the CD's 8 entries lower, with 33..36 below the CD's first entry.
		static constexpr uint16_t kFloppyLow[8] = {33, 33, 34, 34, 35, 35, 36, 36};
		const int hz = _cd ? kSpeakerPitch[idx] : idx < 8 ? kFloppyLow[idx] : kSpeakerPitch[idx - 8];
		_freq = 1193182.0 / (1331000 / hz);
	}
};

// patch.101: 128 little-endian envelope offsets (by program), then the envelopes.
bool patchOk(const std::vector<uint8_t> &p) {
	if (p.size() < 258) return false;
	for (int i = 0; i < 128; i++) if ((size_t)(p[2 * i] | (p[2 * i + 1] << 8)) >= p.size()) return false;
	return true;
}

} // namespace

std::unique_ptr<Synth> makeCmsSynth(const std::vector<uint8_t> &patch, bool cd) {
	if (!patchOk(patch)) return nullptr;
	return std::make_unique<CmsSynth>(patch, cd);
}

std::unique_ptr<Synth> makeSpeakerSynth(bool cd) { return std::make_unique<SpeakerSynth>(cd); }

std::unique_ptr<Synth> makeTandySynth(const std::vector<uint8_t> &patch, bool ps1, bool cd) {
	if (!patchOk(patch)) return nullptr;
	return std::make_unique<TandySynth>(patch, ps1, cd);
}

} // namespace jones
