// SCI1 bytecode interpreter (clean-room).
//
// Memory model: a Value is {segment, offset}. Segment 0 means "plain 16-bit integer in offset".
// Segments: 1 = clones (dynamically created objects), 2 = the VM stack, 3.. = loaded scripts.
// Script-relative pointers (flagged by the script's relocation block) become {scriptSegment, offset}.
#pragma once
#include "resource.h"
#include "script.h"
#include <functional>
#include <map>
#include <memory>
#include <stdexcept>
#include <cstdlib>
#include <set>
#include <string>
#include <unordered_map>
#include <vector>

namespace jones {

struct Value {
	uint16_t seg = 0, off = 0;
	bool isInt() const { return seg == 0; }
	bool isZero() const { return seg == 0 && off == 0; }
	int16_t s() const { return (int16_t)off; }
	bool operator==(const Value &o) const { return seg == o.seg && off == o.off; }
	bool operator!=(const Value &o) const { return !(*this == o); }
};
inline Value I(int v) { Value x; x.off = (uint16_t)v; return x; }

class VmError : public std::runtime_error {
public:
	using std::runtime_error::runtime_error;
};
// Thrown when the game calls a kernel function nobody has implemented yet.
class KernelMissing : public VmError {
public:
	KernelMissing(int id, const std::string &name) : VmError("kernel function not implemented: " + name), id(id), name(name) {}
	int id;
	std::string name;
	std::string detail; // arguments and call stack at the point of the call
};

struct Obj {
	std::vector<Value> props;          // species, superClass, -info-, name, ...
	const ScriptObject *def = nullptr; // method table (and, for classes, property selector ids)
	uint16_t seg = 0;                  // segment of the script that owns the code/def
	bool isClass = false;
	bool alive = true;
};

struct ScriptRT {
	Script s;
	std::vector<uint8_t> initData;   // the script's data as loaded (DisposeScript: the next load starts from it again)
	uint16_t seg = 0;
	std::vector<Value> locals;
	std::unordered_map<uint16_t, std::unique_ptr<Obj>> objs; // keyed by property-start offset
};

class Vm {
public:
	using KernelFn = std::function<Value(Vm &, int argc, Value *argv)>;

	explicit Vm(const ResourceManager &rm);
	const ResourceManager &resources() const { return _rm; }

	// Loads vocabularies, the class table and script 0. Throws VmError on failure.
	void boot();
	Value gameObject();

	// Sends `selector` (by name) to an object and runs it to completion.
	Value send(Value obj, const std::string &selector, const std::vector<Value> &args = {});
	Value send(Value obj, uint16_t selector, const std::vector<Value> &args = {});

	void setKernel(const std::string &name, KernelFn fn);
	const std::vector<std::string> &kernelNames() const { return _kernelNames; }
	const std::vector<std::string> &selectorNames() const { return _selNames; }
	int selectorId(const std::string &name) const;

	// Introspection used by kernel functions and tools.
	Obj *objectAt(Value v);
	Obj *classByNumber(uint16_t n);
	ScriptRT *loadScript(uint16_t number);
	// DisposeScript (replay rules 5): the game is done with the script. Its next load by the game (ScriptID, a call into it)
	// starts it afresh, as the original's reload does: locals, objects' properties and data as in the resource. The
	// objects keep their addresses (nothing is freed). Host-side lookups (loadScript) do not count as loads.
	void disposeScript(uint16_t number) { if (number) _disposed.insert(number); }
	ScriptRT *gameLoadScript(uint16_t number);
	Obj *gameClass(uint16_t n);
	Value acc() const { return _acc; }
	Value exportOf(uint16_t script, uint16_t entry);
	// Runs exported procedure `entry` of `script` (as the calle instruction would) from outside the game's code, e.g.
	// from a kernel call the game is waiting in; the accumulator and rest count are left as they were.
	Value callExport(uint16_t script, uint16_t entry, const std::vector<Value> &args = {});
	// Scripts are appended in load order (their segment numbers). A look at the game that must leave no trace
	// (online: a screen opened during another player's turn) unloads what it loaded: back to `count` scripts.
	size_t scriptCount() const { return _bySeg.size(); }
	void truncateScripts(size_t count);
	std::string describe(Value v);
	std::string readString(Value v);
	void writeString(Value v, const std::string &s);
	int getByte(Value v, int i);
	bool setByte(Value v, int i, int b);
	Value allocBytes(size_t n);            // zeroed scratch memory (segment kSegMem)
	uint8_t *bytes(Value v);               // raw bytes behind a mem or script-string pointer
	Value *cell(Value v);                  // writable stack/locals cell behind a pointer, or nullptr
	bool respondsTo(Value obj, uint16_t selector);
	Value cloneObject(Value src);          // Clone kernel
	void disposeClone(Value v);            // DisposeClone kernel
	std::string where() const; // call-stack summary for error messages

	void setTrace(std::function<void(const std::string &)> t) { _trace = std::move(t); }
	// Diagnostics: return 0 from unimplemented kernels and log each distinct call instead of stopping.
	void setStubMissing(bool on) { _stubMissing = on; }
	const std::vector<std::string> &stubLog() const { return _stubLog; }
	uint64_t instructionsExecuted() const { return _insns; }

	// --- saved games ---
	// Serializes all game data (globals, script locals/objects, clones, scratch memory, kernel-held state).
	// Only valid at the top level of the game loop (no nested sends in progress).
	std::vector<uint8_t> saveState();
	// Restores into a freshly booted Vm built from the same game data. Returns false and sets err on mismatch.
	bool loadState(const std::vector<uint8_t> &data, std::string *err);
	// Kernels that keep state outside the VM's own memory register a pair of hooks.
	using StateSave = std::function<void(std::vector<uint8_t> &out)>;
	using StateLoad = std::function<void(const uint8_t *&p, const uint8_t *end)>;
	void addStateProvider(StateSave save, StateLoad load) { _providers.push_back({std::move(save), std::move(load)}); }
	std::function<void(uint32_t)> seedRandom;   // set by registerDeterminism: reseeds the game's Random kernel
	// Replay rules of the online game being played (games.replay_rev): code that changes how a recorded turn replays
	// must keep the old behaviour when this is below the revision that introduced the change. Local games use the newest.
	int compatRev = 1;
	// Game restart (RestartGame): the host builds a fresh VM with `restarting` set; GameIsRestarting reports it until
	// the game clears it. `memorySegment` (MemorySegment) is the few bytes the game carries across the restart.
	bool restarting = false;
	std::vector<uint8_t> memorySegment;
	int depth() const { return (int)_frames.size(); }   // number of sends in progress
	Value &global(int i);
	Value callKernelByName(const std::string &name, const std::vector<Value> &args);

private:
	struct Frame {
		Value self;
		ScriptRT *sc = nullptr;
		uint32_t pc = 0;
		int argp = 0;      // stack index of the argument-count slot
		int argc = 0;
		int tempBase = 0;
		uint16_t selector = 0;
		Value owner;
	};

	Value run(Frame f);
	Value dispatch(Value target, uint16_t selector, int argpIndex, int argc, Value superStart, bool useSuper);
	Value invokeMethod(Value self, Obj *owner, uint16_t codeOff, uint16_t selector, int argpIndex, int argc);
	Value &variable(Frame &f, int kind, int index);
	void push(Value v);
	Value pop();
	bool findMethod(Obj *start, uint16_t selector, Obj *&owner, uint16_t &codeOff);
	int propertyIndex(Obj *o, uint16_t selector);
	Value callKernel(int id, int argc, Value *argv);
	Value makeClone(Value src);
	Value objectValue(const Obj *o);

	const ResourceManager &_rm;
	std::vector<std::string> _selNames, _kernelNames;
	std::unordered_map<std::string, int> _selByName;
	std::vector<uint16_t> _classScript; // class number -> script number
	std::vector<KernelFn> _kernels;

	std::vector<std::unique_ptr<ScriptRT>> _scripts;
	std::map<uint16_t, ScriptRT *> _byNumber;
	std::vector<ScriptRT *> _bySeg; // index = segment id
	std::map<uint16_t, Obj *> _classes;
	std::vector<std::unique_ptr<Obj>> _clones;
	std::vector<size_t> _freeClones;
	std::vector<uint8_t> _mem;
	uint64_t _insnLimit = getenv("MAXINS") ? strtoull(getenv("MAXINS"), nullptr, 10) : 0;
	int _lofsMode = 0;   // 0 unknown, 1 absolute (CD), 2 relative (floppy)
	bool _stubMissing = false;
	bool _traceKernels = getenv("JTRACE") != nullptr;
	std::set<std::string> _stubbed;
	std::vector<std::string> _stubLog;

	std::vector<Value> _stack;
	int _sp = 0;
	Value _acc, _prev;
	int _rest = 0;
	int _depth = 0;
	uint64_t _insns = 0;
	std::vector<Frame *> _frames; // live frames, innermost last (for diagnostics)
	std::set<uint16_t> _disposed; // scripts disposed and not yet loaded again (see disposeScript)
	std::function<void(const std::string &)> _trace;
	struct Provider { StateSave save; StateLoad load; };
	std::vector<Provider> _providers;
};

} // namespace jones
