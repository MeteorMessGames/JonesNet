#include "kernels.h"
#include <algorithm>
#include <cstring>
#include <sys/stat.h>
#include <memory>

namespace jones {

void registerKernels(Vm &vm) {
	registerCoreKernels(vm);
	// --- environment ---
	auto dir = std::make_shared<Value>();   // per game: a static here pointed into the previous game's memory after a rebuild
	vm.setKernel("GetSaveDir", [dir](Vm &v, int, Value *) {
		if (dir->isZero()) { *dir = v.allocBytes(64); std::memcpy(v.bytes(*dir), "./", 3); }
		return *dir;
	});
	// Returns whether this game was started by RestartGame; any argument clears the flag (the game does that
	// at the end of its first cycle).
	vm.setKernel("GameIsRestarting", [](Vm &v, int argc, Value *) {
		int was = v.restarting ? 1 : 0;
		if (argc) v.restarting = false;
		return I(was);
	});
	vm.setKernel("RestartGame", [](Vm &, int, Value *) -> Value { throw RestartGameRequested{}; });
	// MemorySegment(0, ptr, size): keep `size` bytes (0 = the string and its terminator) across a restart;
	// MemorySegment(1, ptr): copy them back to ptr. Jones keeps the number of players and the game length here.
	vm.setKernel("MemorySegment", [](Vm &v, int argc, Value *a) {
		if (argc < 2) return Value();
		if (a[0].off == 0) {
			int n = argc > 2 ? a[2].off : 0;
			if (n <= 0) n = (int)v.readString(a[1]).size() + 1;
			n = std::min(n, 256);
			v.memorySegment.clear();
			for (int i = 0; i < n; i++) v.memorySegment.push_back((uint8_t)v.getByte(a[1], i));
		} else {
			for (size_t i = 0; i < v.memorySegment.size(); i++) v.setByte(a[1], (int)i, v.memorySegment[i]);
		}
		return a[1];
	});
	// ReadNumber(string): decimal, or hex after '$', optional minus sign, leading blanks skipped.
	vm.setKernel("ReadNumber", [](Vm &v, int, Value *a) {
		std::string s = v.readString(a[0]);
		size_t i = 0;
		while (i < s.size() && (s[i] == ' ' || s[i] == '\t')) i++;
		bool neg = i < s.size() && s[i] == '-';
		if (neg) i++;
		int base = 10;
		if (i < s.size() && s[i] == '$') { base = 16; i++; }
		int n = 0;
		for (; i < s.size(); i++) {
			int c = (unsigned char)s[i], d = c >= '0' && c <= '9' ? c - '0' : base == 16 && c >= 'a' && c <= 'f' ? c - 'a' + 10 : base == 16 && c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
			if (d < 0) break;
			n = n * base + d;
		}
		return I(neg ? -n : n);
	});
	// Free memory, only shown by the debug readout: report plenty.
	vm.setKernel("MemoryInfo", [](Vm &, int, Value *) { return I(0x7fff); });
	vm.setKernel("ValidPath", [](Vm &v, int, Value *a) {
		struct stat st;
		std::string p = v.readString(a[0]);
		return I(!p.empty() && stat(p.c_str(), &st) == 0 && S_ISDIR(st.st_mode) ? 1 : 0);
	});
	vm.setKernel("SetDebug", [](Vm &, int, Value *) { return Value(); });   // the original's debugger
	vm.setKernel("GetCWD", [](Vm &v, int, Value *a) {
		if (uint8_t *p = v.bytes(a[0])) std::memcpy(p, "./", 3);
		return a[0];
	});
	vm.setKernel("HaveMouse", [](Vm &, int, Value *) { return I(1); });
	vm.setKernel("SetCursor", [](Vm &, int, Value *) { return Value(); });
	vm.setKernel("Wait", [](Vm &, int, Value *) { return I(1); });
	// --- scripts and objects ---
	vm.setKernel("ScriptID", [](Vm &v, int argc, Value *a) {
		return v.exportOf(a[0].off, argc > 1 ? a[1].off : 0);
	});
	vm.setKernel("Clone", [](Vm &v, int, Value *a) { return v.cloneObject(a[0]); });
	vm.setKernel("DisposeClone", [](Vm &v, int, Value *a) { v.disposeClone(a[0]); return Value(); });
	vm.setKernel("IsObject", [](Vm &v, int, Value *a) { return I(v.objectAt(a[0]) ? 1 : 0); });
	vm.setKernel("RespondsTo", [](Vm &v, int, Value *a) {
		return I(v.respondsTo(a[0], a[1].off) ? 1 : 0);
	});
	// DisposeScript: scripts stay resident; from replay rules 5 the next load starts the script afresh (Vm::disposeScript),
	// and the result is the second argument or the value before the call, as the original's (a building's dialog returns
	// its answer through it). Before rules 5: nothing, and 0.
	vm.setKernel("DisposeScript", [](Vm &v, int argc, Value *a) {
		if (v.compatRev < 5) return Value();
		v.disposeScript(a[0].off);
		return argc > 1 ? a[1] : v.acc();
	});
	vm.setKernel("Load", [](Vm &, int, Value *) { return Value(); });          // resources load on demand
	vm.setKernel("UnLoad", [](Vm &, int, Value *) { return Value(); });
}

} // namespace jones
