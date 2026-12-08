// State the game's logic can observe that is not part of the VM's own memory. Making it part of save games, and
// seedable, lets the same save plus the same inputs play out identically on any machine (online replay).
#include "graphics.h"
#include "kernels.h"
#include "vm.h"
#include <random>
#include <sstream>

namespace jones {

void registerDeterminism(Vm &vm, Graphics &gfx) {
	auto rng = std::make_shared<std::mt19937>(0x4a6f6e65u);
	vm.seedRandom = [rng](uint32_t seed) { rng->seed(seed); };
	vm.setKernel("Random", [rng](Vm &, int argc, Value *a) {
		if (argc < 2) return I(0);
		int lo = a[0].s(), hi = a[1].s();
		if (hi < lo) std::swap(lo, hi);
		return I(lo + (int)((*rng)() % (unsigned)(hi - lo + 1)));
	});
	Graphics *G = &gfx;
	vm.addStateProvider(
		[rng, G](std::vector<uint8_t> &out) {
			std::ostringstream os;
			os << *rng;
			std::string st = os.str();
			auto put32 = [&](uint32_t v) { for (int i = 0; i < 4; i++) out.push_back((v >> (8 * i)) & 255); };
			put32((uint32_t)st.size());
			out.insert(out.end(), st.begin(), st.end());
			put32((uint32_t)G->zeroWaits);
			put32((uint32_t)((uint64_t)G->timeBase & 0xffffffffu));
			put32((uint32_t)((uint64_t)G->timeBase >> 32));
		},
		[rng, G](const uint8_t *&p, const uint8_t *end) {
			// Saves from before this state existed simply end here: keep the defaults.
			auto get32 = [&](uint32_t &v) { if (end - p < 4) return false; v = p[0] | (p[1] << 8) | (p[2] << 16) | ((uint32_t)p[3] << 24); p += 4; return true; };
			uint32_t n, z, lo, hi;
			if (!get32(n) || (uint32_t)(end - p) < n) return;
			std::istringstream is(std::string(p, p + n));
			p += n;
			is >> *rng;
			if (!get32(z) || !get32(lo) || !get32(hi)) return;
			G->zeroWaits = (int)z;
			G->timeBase = (long long)(((uint64_t)hi << 32) | lo);
		});
}

} // namespace jones
