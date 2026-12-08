// disasm <dir> [script number]: sweeps every code block; reports alignment errors and an opcode histogram.
// With a script number, prints a listing of that script's code.
#include "opcodes.h"
#include "resource.h"
#include "script.h"
#include <cstdio>
#include <cstring>
#include <map>

using namespace jones;

static int rd16(const std::vector<uint8_t> &d, size_t p) { return d[p] | (d[p + 1] << 8); }

int main(int argc, char **argv) {
	if (argc < 2) return 2;
	ResourceManager rm;
	if (!rm.open(argv[1])) { fprintf(stderr, "%s\n", rm.error().c_str()); return 1; }
	int only = argc > 2 ? atoi(argv[2]) : -1;
	std::map<int, long> hist, culprit;
	int blocks = 0, misaligned = 0, invalid = 0;
	for (auto &e : rm.entries()) {
		if (strcmp(resTypeName(e.type), "script")) continue;
		if (only >= 0 && e.number != only) continue;
		std::vector<uint8_t> d; Script s;
		if (!rm.read(e, d) || !parseScript(e.number, d, s)) continue;
		for (auto &b : s.blocks) {
			if (b.type != kBlkCode) continue;
			blocks++;
			size_t pc = b.pos + 4, end = b.pos + b.size;
			bool bad = false;
			std::vector<std::pair<int,int>> recent; // (real op, isByte)
			while (pc < end) {
				uint8_t byte = d[pc], r = byte >> 1; bool isB = byte & 1;
				Operand k = opOperands(r);
				if (k == opdInvalid) { invalid++; bad = true; for (size_t q = recent.size() > 3 ? recent.size() - 3 : 0; q < recent.size(); q++) culprit[recent[q].first * 2 + recent[q].second]++; static int shown = 0; if (only >= 0 || shown++ < 14) printf("script %u block@%u: byte %02x (op %02x) at +%zu, %zu bytes before block end\n", e.number, b.pos, byte, r, pc - b.pos, end - pc); break; }
				hist[r]++; recent.push_back({r, isB ? 1 : 0});
				size_t start = pc++;
				auto get = [&](bool byteSz, bool sgn) -> int {
					if (byteSz) { int v = d[pc++]; return sgn ? (int8_t)v : v; }
					int v = rd16(d, pc); pc += 2; return sgn ? (int16_t)v : v;
				};
				int a = 0, b2 = 0, c = 0;
				switch (k) {
				case opdNone: break;
				case opdSigned: a = get(isB, true); break;
				case opdUnsigned: a = get(isB, false); break;
				case opdByteOnly: a = get(true, false); break;
				case opdCall: a = get(isB, true); b2 = get(true, false); break;
				case opdIdxByte: a = get(isB, false); b2 = get(true, false); break;
				case opdCalle: a = get(isB, false); b2 = get(isB, false); c = get(true, false); break;
				case opdSuper: a = get(isB, false); b2 = get(true, false); break;
				case opdLea: a = get(isB, false); b2 = get(isB, false); break;
				default: break;
				}
				if (only >= 0) printf("%04zx: %-9s %d %d %d\n", start, opName(r), a, b2, c);
			}
			if (!bad && pc != end) { misaligned++; if (only >= 0) printf("MISALIGNED block at %u: ended at %zu, expected %zu\n", b.pos, pc, end); }
		}
	}
	if (only < 0) {
		printf("%d code blocks swept: %d misaligned, %d with unknown opcodes\n", blocks, misaligned, invalid);
		printf("opcodes among the 3 instructions before each desync (byte value: count):");
		for (auto &c : culprit) printf(" %02x[%s]:%ld", c.first, opName(c.first >> 1), c.second);
		printf("\n");
		printf("opcodes used (real op: count):");
		for (auto &h : hist) printf(" %02x:%ld", h.first, h.second);
		printf("\n");
	}
	return misaligned || invalid ? 1 : 0;
}
