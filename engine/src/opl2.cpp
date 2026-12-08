#include "opl2.h"
#include <algorithm>
#include <cmath>

namespace jones {
namespace {
const int kOp1[9] = {0, 1, 2, 8, 9, 10, 16, 17, 18};   // register offset of each channel's modulator
int slotOf(int off) { int g = off / 8, w = off % 8; if (w >= 6 || g > 2) return -1; return (g * 3 + w % 3) * 2 + w / 3; }
const float kMul[16] = {0.5f, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 10, 12, 12, 15, 15};
const double kKslRom[16] = {0, 32, 40, 45, 48, 51, 53, 55, 56, 58, 59, 60, 61, 62, 63, 64};

// Seconds for a full 96 dB travel at a given 4-bit rate (before key-scale rate adjustment).
double decayTime(double rate) { return rate <= 0 ? 1e9 : 39.28 / std::pow(2.0, rate - 1); }
double attackTime(double rate) { return rate <= 0 ? 1e9 : 2.826 / std::pow(2.0, rate - 1); }
}

Opl2::Opl2() {}

void Opl2::keyChange(int c, bool on) {
	if (ch[c].keyOn == on) return;
	ch[c].keyOn = on;
	for (int k = 0; k < 2; k++) {
		Op &o = op[c * 2 + k];
		if (on) { o.state = 1; o.phase = 0; }
		else if (o.state != 0) o.state = 4;
	}
}

void Opl2::write(int reg, int v) {
	reg &= 255; v &= 255;
	regs[reg] = v;
	int hi = reg & 0xe0;
	if (reg == 0xbd) { deepTrem = v & 0x80; deepVib = v & 0x40; return; }
	if (hi == 0x20 || hi == 0x40 || hi == 0x60 || hi == 0x80 || hi == 0xe0) {
		int s = slotOf(reg & 31);
		if (s < 0) return;
		Op &o = op[s];
		switch (hi) {
		case 0x20: o.am = v & 0x80; o.vib = v & 0x40; o.egt = v & 0x20; o.ksr = v & 0x10; o.mult = v & 15; break;
		case 0x40: o.ksl = v >> 6; o.tl = v & 63; break;
		case 0x60: o.ar = v >> 4; o.dr = v & 15; break;
		case 0x80: o.sl = v >> 4; o.rr = v & 15; break;
		case 0xe0: o.wave = v & 3; break;
		}
		return;
	}
	if (reg >= 0xa0 && reg <= 0xa8) { ch[reg - 0xa0].fnum = (ch[reg - 0xa0].fnum & 0x300) | v; return; }
	if (reg >= 0xb0 && reg <= 0xb8) {
		Chan &c = ch[reg - 0xb0];
		c.fnum = (c.fnum & 0xff) | ((v & 3) << 8);
		c.block = (v >> 2) & 7;
		keyChange(reg - 0xb0, v & 0x20);
		return;
	}
	if (reg >= 0xc0 && reg <= 0xc8) { Chan &c = ch[reg - 0xc0]; c.fb = (v >> 1) & 7; c.add = v & 1; }
}

float Opl2::opOut(Op &o, const Chan &c, int idx, float mod, float trem, float vib) {
	// --- envelope ---
	int ksrBits = (c.block << 1) | (c.fnum >> 9);
	double ksrOff = (o.ksr ? ksrBits : ksrBits >> 2) / 4.0;
	auto rateOf = [&](int r) { return r == 0 ? 0.0 : r + ksrOff; };
	const double dt = 1.0 / Opl2::kRate;
	switch (o.state) {
	case 1: {
		if (o.ar >= 15) { o.env = 0; }
		else if (o.ar > 0) o.env -= (o.env * 0.8 + 0.5) * (dt / attackTime(rateOf(o.ar))) * 6.0;
		if (o.env <= 0.2) { o.env = 0; o.state = 2; }
		break;
	}
	case 2: {
		double target = o.sl == 15 ? 93 : o.sl * 3;
		o.env += 96.0 * dt / decayTime(rateOf(o.dr));
		if (o.env >= target) { o.env = target; o.state = o.egt ? 3 : 4; }
		break;
	}
	case 3: break;
	case 4:
		o.env += 96.0 * dt / decayTime(rateOf(o.rr));
		if (o.env >= 96) { o.env = 96; o.state = 0; }
		break;
	default: break;
	}
	if (o.state == 0) return 0;
	// --- phase ---
	double inc = c.fnum * std::pow(2.0, c.block) * kMul[o.mult] / 1048576.0;
	if (o.vib) inc *= 1.0 + vib;
	o.phase += inc;
	o.phase -= std::floor(o.phase);
	double p = o.phase + mod;
	p -= std::floor(p);
	double s = std::sin(p * 6.283185307179586);
	switch (o.wave) {
	case 1: if (s < 0) s = 0; break;
	case 2: s = std::fabs(s); break;
	case 3: s = (p - std::floor(p * 2) / 2 < 0.25) ? std::fabs(s) : 0; break;
	}
	// --- attenuation ---
	double ksl = 0;
	if (o.ksl) {
		double base = kKslRom[c.fnum >> 6] * 4 - (8 - c.block) * 32;   // units of 0.1875 dB
		if (base < 0) base = 0;
		static const int sh[4] = {8, 1, 2, 0};
		ksl = (base / (1 << sh[o.ksl])) * 0.1875;
	}
	double att = o.tl * 0.75 + ksl + o.env + (o.am ? trem : 0);
	if (att >= 96) return 0;
	(void)idx;
	return (float)(s * std::pow(10.0, -att / 20.0));
}

void Opl2::generate(float *out, int n) {
	for (int i = 0; i < n; i++) {
		lfoT += 3.7 / kRate; lfoV += 6.1 / kRate;
		if (lfoT >= 1) lfoT -= 1;
		if (lfoV >= 1) lfoV -= 1;
		float trem = (float)((0.5 - 0.5 * std::cos(lfoT * 6.283185307)) * (deepTrem ? 4.8 : 1.0));
		float vib = (float)(std::sin(lfoV * 6.283185307) * (deepVib ? 0.008 : 0.004));
		float mix = 0;
		for (int c = 0; c < 9; c++) {
			Op &m = op[c * 2], &k = op[c * 2 + 1];
			if (m.state == 0 && k.state == 0) continue;
			double fbMod = ch[c].fb ? (m.out + m.prev) * 0.5 * (std::pow(2.0, ch[c].fb - 1) / 16.0 * 0.5) : 0;   // fb 1..7 -> pi/16 .. 4pi radians
			float mo = opOut(m, ch[c], 0, (float)fbMod, trem, vib);
			m.prev = m.out; m.out = mo;
			if (ch[c].add) {
				float ko = opOut(k, ch[c], 1, 0, trem, vib);
				k.out = ko;
				mix += mo + ko;
			} else {
				float ko = opOut(k, ch[c], 1, mo * 2.0f, trem, vib);   // +-2 cycles (4 pi) peak modulation
				k.out = ko;
				mix += ko;
			}
		}
		out[i] = mix;
	}
}

} // namespace jones
