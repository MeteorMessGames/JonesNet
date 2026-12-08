// A compact OPL2 (YM3812) FM synthesizer, written from the chip's documented behaviour.
// Not bit-exact; aims for the right timbres, envelopes, key scaling, tremolo/vibrato and feedback.
#pragma once
#include <cstdint>

namespace jones {

class Opl2 {
public:
	static constexpr double kRate = 49716.0;
	Opl2();
	void write(int reg, int val);
	// Renders mono samples at kRate into out (float, roughly -1..1 per full-scale carrier).
	void generate(float *out, int n);
private:
	struct Op {
		double phase = 0, env = 96;     // env: attenuation in dB (96 = silent)
		int state = 0;                  // 0 off, 1 attack, 2 decay, 3 sustain, 4 release
		float out = 0, prev = 0;
		int ar = 0, dr = 0, sl = 0, rr = 0, tl = 0, ksl = 0, mult = 1, wave = 0;
		bool am = false, vib = false, egt = false, ksr = false;
	};
	struct Chan { int fnum = 0, block = 0; bool keyOn = false; int fb = 0; bool add = false; };
	void keyChange(int ch, bool on);
	float opOut(Op &o, const Chan &c, int idx, float mod, float trem, float vib);
	int regs[256] = {};
	Op op[18];
	Chan ch[9];
	bool deepTrem = false, deepVib = false;
	double lfoT = 0, lfoV = 0;
};

} // namespace jones
