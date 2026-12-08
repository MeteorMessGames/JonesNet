#include "opcodes.h"
#include <cstdio>

namespace jones {

static const char *kBase[0x40] = {
	"bnot", "add", "sub", "mul", "div", "mod", "shr", "shl", "xor", "and", "or", "neg", "not",
	"eq?", "ne?", "gt?", "ge?", "lt?", "le?", "ugt?", "uge?", "ult?", "ule?",
	"bt", "bnt", "jmp", "ldi", "push", "pushi", "toss", "dup", "link",
	"call", "callk", "callb", "calle", "ret", "send", nullptr, nullptr,
	"class", nullptr, "self", "super", "&rest", "lea", "selfID", nullptr,
	"pprev", "pToa", "aTop", "pTos", "sTop", "ipToa", "dpToa", "ipTos", "dpTos",
	"lofsa", "lofss", "push0", "push1", "push2", "pushSelf", "line"};

const char *opName(uint8_t r) {
	if (r < 0x40) return kBase[r];
	static const char *kinds[] = {"g", "l", "t", "p"};
	static const char *groups[16] = {"la", "ls", "lai", "lsi", "sa", "ss", "sai", "ssi",
	                                 "+a", "+s", "+ai", "+si", "-a", "-s", "-ai", "-si"};
	// 0x40-0x5f: load/store (8 groups x 4 kinds); 0x60-0x7f: increment (+) and decrement (-) groups.
	static char buf[16][4][8];
	int g = (r - 0x40) >> 2, k = r & 3;
	if (r > 0x7f) return nullptr;
	snprintf(buf[g][k], sizeof(buf[g][k]), "%s%s", groups[g], kinds[k]);
	return buf[g][k];
}

Operand opOperands(uint8_t r) {
	if (r >= 0x40) return r <= 0x7f ? opdUnsigned : opdInvalid;
	if (!kBase[r]) return opdInvalid;
	switch (r) {
	case opBt: case opBnt: case opJmp: case opLdi: case opPushi: return opdSigned;
	case opSend: case opSelf: return opdByteOnly;
	case opLink: case opClass: case opRest:
	case opPToa: case opATop: case opPTos: case opSTop: case opIpToa: case opDpToa: case opIpTos: case opDpTos:
	case opLofsa: case opLofss: case opLine: return opdUnsigned;
	case opCall: return opdCall;
	case opCallk: case opCallb: return opdIdxByte;
	case opCalle: return opdCalle;
	case opSuper: return opdSuper;
	case opLea: return opdLea;
	default: return opdNone;
	}
}

} // namespace jones
