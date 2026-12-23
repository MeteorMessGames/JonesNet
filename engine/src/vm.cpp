#include "vm.h"
#include "opcodes.h"
#include "vocab.h"
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <unordered_set>

namespace jones {

namespace {
const uint16_t kSegMem = 0x2000;
const uint16_t kSegClones = 1, kSegStack = 2, kFirstScriptSeg = 3;
const uint16_t kLocalsFlag = 0x4000; // segment id of a script's locals = script segment | kLocalsFlag
const int kStackSize = 16384;
const int kMaxDepth = 400;

inline uint16_t rd16(const std::vector<uint8_t> &d, size_t p) { return (uint16_t)(d[p] | (d[p + 1] << 8)); }
inline bool truthy(Value v) { return v.seg != 0 || v.off != 0; }
} // namespace

Vm::Vm(const ResourceManager &rm) : _rm(rm) {
	_stack.resize(kStackSize);
	_bySeg.assign(kFirstScriptSeg, nullptr);
}

void Vm::setKernel(const std::string &name, KernelFn fn) {
	for (size_t i = 0; i < _kernelNames.size(); i++)
		if (_kernelNames[i] == name) { _kernels[i] = std::move(fn); return; }
	throw VmError("no such kernel function: " + name);
}

int Vm::selectorId(const std::string &name) const {
	auto it = _selByName.find(name);
	return it == _selByName.end() ? -1 : it->second;
}

void Vm::boot() {
	auto load = [&](uint8_t type, uint16_t num, std::vector<uint8_t> &d) {
		const ResEntry *e = _rm.find(type, num);
		if (!e || !_rm.read(*e, d)) throw VmError("missing resource " + std::string(resTypeName(type)) + " " + std::to_string(num));
	};
	std::vector<uint8_t> d;
	load((uint8_t)ResType::Vocab, 997, d);
	if (!parseSelectorNames(d, _selNames)) throw VmError("bad selector vocabulary");
	for (size_t i = 0; i < _selNames.size(); i++) _selByName[_selNames[i]] = (int)i;
	load((uint8_t)ResType::Vocab, 999, d);
	if (!parseKernelNames(d, _kernelNames)) throw VmError("bad kernel vocabulary");
	// The vocabulary stops at FileIO, but the interpreters' tables go on: the digital-audio kernels, then AvoidPath,
	// Sort, ATan and Lock (the floppy release's board room calls Lock, number 122, to keep its fonts and views loaded).
	{
		static const char *const extra[] = {"DoAudio", "DoSync", "AvoidPath", "Sort", "ATan", "Lock"};
		for (size_t i = _kernelNames.size() >= 117 ? _kernelNames.size() - 117 : 6; i < 6; i++) _kernelNames.push_back(extra[i]);
	}
	_kernels.assign(_kernelNames.size(), nullptr);
	load((uint8_t)ResType::Vocab, 996, d);
	for (size_t i = 0; i + 3 < d.size(); i += 4) _classScript.push_back(rd16(d, i + 2));
	loadScript(0);
}

ScriptRT *Vm::loadScript(uint16_t number) {
	auto it = _byNumber.find(number);
	if (it != _byNumber.end()) return it->second;
	const ResEntry *e = _rm.find((uint8_t)ResType::Script, number);
	std::vector<uint8_t> d;
	if (!e || !_rm.read(*e, d)) throw VmError("script " + std::to_string(number) + " not found");
	auto sc = std::make_unique<ScriptRT>();
	if (!parseScript(number, d, sc->s)) throw VmError(sc->s.error);
	sc->initData = sc->s.data;
	sc->seg = (uint16_t)_bySeg.size();
	ScriptRT *raw = sc.get();
	_bySeg.push_back(raw);
	_byNumber[number] = raw;
	_scripts.push_back(std::move(sc));

	std::unordered_set<uint16_t> reloc(raw->s.relocs.begin(), raw->s.relocs.end());
	auto word = [&](size_t pos) -> Value {
		uint16_t w = rd16(raw->s.data, pos);
		Value v;
		v.off = w;
		if (reloc.count((uint16_t)pos)) v.seg = raw->seg; // script-relative pointer
		return v;
	};
	for (auto &b : raw->s.blocks) {
		if (b.type != kBlkLocals) continue;
		for (size_t p = b.pos + 4; p + 1 < b.pos + b.size; p += 2) raw->locals.push_back(word(p));
	}
	for (auto &so : raw->s.objects) {
		auto o = std::make_unique<Obj>();
		o->def = &so;
		o->seg = raw->seg;
		o->isClass = so.isClass;
		uint16_t start = (uint16_t)(so.blockPos + 4 + 8);
		for (uint16_t i = 0; i < so.propCount; i++) o->props.push_back(word(start + 2u * i));
		if (so.isClass) _classes[o->props[0].off] = o.get();
		raw->objs[start] = std::move(o);
	}
	return raw;
}

ScriptRT *Vm::gameLoadScript(uint16_t number) {
	ScriptRT *sc = loadScript(number);
	if (_disposed.empty() || !_disposed.count(number)) return sc;
	for (Frame *f : _frames) if (f->sc == sc) return sc;   // still running (a script that disposed itself and is re-entered): later
	_disposed.erase(number);
	sc->s.data = sc->initData;
	std::unordered_set<uint16_t> reloc(sc->s.relocs.begin(), sc->s.relocs.end());
	auto word = [&](size_t pos) -> Value {
		Value v;
		v.off = rd16(sc->s.data, pos);
		if (reloc.count((uint16_t)pos)) v.seg = sc->seg;
		return v;
	};
	size_t li = 0;
	for (auto &b : sc->s.blocks) {
		if (b.type != kBlkLocals) continue;
		for (size_t p = b.pos + 4; p + 1 < b.pos + b.size && li < sc->locals.size(); p += 2) sc->locals[li++] = word(p);
	}
	for (auto &kv : sc->objs) {
		Obj &o = *kv.second;
		uint16_t start = (uint16_t)(o.def->blockPos + 4 + 8);
		for (uint16_t i = 0; i < o.def->propCount && i < o.props.size(); i++) o.props[i] = word(start + 2u * i);
		o.alive = true;
	}
	return sc;
}

Obj *Vm::gameClass(uint16_t n) {   // the class and super instructions load the class's script (afresh if disposed)
	if (!_disposed.empty() && n < _classScript.size() && _disposed.count(_classScript[n])) gameLoadScript(_classScript[n]);
	return classByNumber(n);
}

Obj *Vm::objectAt(Value v) {
	if (v.seg == kSegClones) return v.off >= 1 && v.off <= _clones.size() && _clones[v.off - 1]->alive ? _clones[v.off - 1].get() : nullptr;
	if (v.seg >= kFirstScriptSeg && v.seg < _bySeg.size() && _bySeg[v.seg]) {
		auto &m = _bySeg[v.seg]->objs;
		auto it = m.find(v.off);
		return it == m.end() ? nullptr : it->second.get();
	}
	return nullptr;
}

Value Vm::objectValue(const Obj *o) {
	// Script objects: property start offset; clones: 1-based index.
	if (!o) return Value();
	Value v;
	v.seg = o->seg;
	for (auto &kv : _bySeg[o->seg]->objs)
		if (kv.second.get() == o) { v.off = kv.first; return v; }
	for (size_t i = 0; i < _clones.size(); i++)
		if (_clones[i].get() == o) { v.seg = kSegClones; v.off = (uint16_t)(i + 1); return v; }
	return Value();
}

Obj *Vm::classByNumber(uint16_t n) {
	auto it = _classes.find(n);
	if (it != _classes.end()) return it->second;
	if (n < _classScript.size()) {
		loadScript(_classScript[n]);
		it = _classes.find(n);
		if (it != _classes.end()) return it->second;
	}
	return nullptr;
}

Value Vm::exportOf(uint16_t script, uint16_t entry) {
	ScriptRT *sc = gameLoadScript(script);
	if (entry >= sc->s.exports.size()) throw VmError("script " + std::to_string(script) + " has no export " + std::to_string(entry));
	Value v;
	v.seg = sc->seg;
	v.off = sc->s.exports[entry];
	return v;
}

Value Vm::gameObject() { return exportOf(0, 0); }

Value Vm::callExport(uint16_t script, uint16_t entry, const std::vector<Value> &args) {
	ScriptRT *t = gameLoadScript(script);
	if (entry >= t->s.exports.size()) throw VmError("export " + std::to_string(entry) + " missing in script " + std::to_string(script));
	const Value acc = _acc, prev = _prev;
	const int rest = _rest, base = _sp;
	push(I((int)args.size()));
	for (auto &a : args) push(a);
	Frame nf;
	nf.self = gameObject();
	nf.argp = base;
	nf.argc = (int)args.size();
	nf.tempBase = _sp;
	nf.sc = t;
	nf.pc = t->s.exports[entry];
	_rest = 0;
	Value r;
	try { r = run(nf); } catch (...) { _sp = base; _acc = acc; _prev = prev; _rest = rest; throw; }
	_sp = base; _acc = acc; _prev = prev; _rest = rest;
	return r;
}

void Vm::truncateScripts(size_t count) {
	if (count < 3) count = 3;
	while (_bySeg.size() > count) {
		ScriptRT *sc = _bySeg.back();
		_bySeg.pop_back();
		if (!sc) continue;
		for (auto it = _classes.begin(); it != _classes.end();) {
			if (it->second && it->second->seg == sc->seg) it = _classes.erase(it); else ++it;
		}
		auto bn = _byNumber.find(sc->s.number);
		if (bn != _byNumber.end() && bn->second == sc) _byNumber.erase(bn);
		for (auto it = _scripts.begin(); it != _scripts.end(); ++it) if (it->get() == sc) { _scripts.erase(it); break; }
	}
}

// Byte access that works for every kind of memory a string can live in. Stack and locals are arrays
// of 16-bit words in this VM (a byte string stored there packs two characters per cell).
int Vm::getByte(Value v, int i) {
	uint32_t at = (uint32_t)v.off + i;
	if (v.seg == kSegMem) return at < _mem.size() ? _mem[at] : 0;
	if (v.seg >= kFirstScriptSeg && v.seg < _bySeg.size() && _bySeg[v.seg]) {
		auto &d = _bySeg[v.seg]->s.data;
		return at < d.size() ? d[at] : 0;
	}
	Value c = v; c.off = (uint16_t)(at & ~1u);
	if (Value *cp = cell(c)) return (at & 1) ? (cp->off >> 8) : (cp->off & 0xff);
	return 0;
}

bool Vm::setByte(Value v, int i, int b) {
	uint32_t at = (uint32_t)v.off + i;
	if (v.seg == kSegMem) { if (at >= _mem.size()) return false; _mem[at] = (uint8_t)b; return true; }
	if (v.seg >= kFirstScriptSeg && v.seg < _bySeg.size() && _bySeg[v.seg]) {
		auto &d = _bySeg[v.seg]->s.data;
		if (at >= d.size()) return false;
		d[at] = (uint8_t)b;
		return true;
	}
	Value c = v; c.off = (uint16_t)(at & ~1u);
	Value *cp = cell(c);
	if (!cp) return false;
	cp->seg = 0;
	cp->off = (at & 1) ? (uint16_t)((cp->off & 0x00ff) | (b << 8)) : (uint16_t)((cp->off & 0xff00) | (b & 0xff));
	return true;
}

std::string Vm::readString(Value v) {
	std::string out;
	if (v.isInt()) return out;
	for (int i = 0; i < 4096; i++) {
		int b = getByte(v, i);
		if (!b) break;
		out += (char)b;
	}
	return out;
}

void Vm::writeString(Value v, const std::string &s) {
	for (size_t i = 0; i < s.size(); i++) setByte(v, (int)i, (uint8_t)s[i]);
	setByte(v, (int)s.size(), 0);
}

Value Vm::allocBytes(size_t n) {
	if (_mem.empty()) _mem.resize(2);
	size_t at = _mem.size();
	_mem.resize(at + n + (n & 1));
	if (at > 0xffff) throw VmError("scratch memory exhausted");
	Value v; v.seg = kSegMem; v.off = (uint16_t)at;
	return v;
}

uint8_t *Vm::bytes(Value v) {
	if (v.seg == kSegMem) return v.off < _mem.size() ? &_mem[v.off] : nullptr;
	if (v.seg >= kFirstScriptSeg && v.seg < _bySeg.size() && _bySeg[v.seg] && v.off < _bySeg[v.seg]->s.data.size())
		return &_bySeg[v.seg]->s.data[v.off];
	return nullptr;
}

Value *Vm::cell(Value v) {
	if (v.seg == kSegStack) return v.off / 2u < _stack.size() ? &_stack[v.off / 2u] : nullptr;
	if (v.seg & kLocalsFlag) {
		uint16_t s = v.seg & ~kLocalsFlag;
		if (s < _bySeg.size() && _bySeg[s] && v.off / 2u < _bySeg[s]->locals.size()) return &_bySeg[s]->locals[v.off / 2u];
	}
	return nullptr;
}

std::string Vm::describe(Value v) {
	char buf[64];
	if (v.isInt()) { snprintf(buf, sizeof(buf), "%d", v.s()); return buf; }
	if (Obj *o = objectAt(v)) {
		std::string name = o->props.size() > 3 ? readString(o->props[3]) : "";
		snprintf(buf, sizeof(buf), "%s<%04x:%04x>", name.c_str(), v.seg, v.off);
		return buf;
	}
	snprintf(buf, sizeof(buf), "ptr<%04x:%04x>", v.seg, v.off);
	return buf;
}

std::string Vm::where() const {
	std::string out;
	for (size_t i = _frames.size(); i-- > 0 && _frames.size() - i <= 8;) {
		const Frame *f = _frames[i];
		char buf[160];
		snprintf(buf, sizeof(buf), "  in script %u at %04x, selector %s\n", f->sc->s.number, f->pc,
		         f->selector < _selNames.size() ? _selNames[f->selector].c_str() : "?");
		out += buf;
	}
	return out;
}

void Vm::push(Value v) {
	if (_sp >= kStackSize) throw VmError("VM stack overflow");
	_stack[_sp++] = v;
}

Value Vm::pop() {
	if (_sp <= 0) throw VmError("VM stack underflow");
	return _stack[--_sp];
}

Value &Vm::variable(Frame &f, int kind, int index) {
	switch (kind) {
	case 0: {
		ScriptRT *g = _byNumber.at(0);
		if (index < 0 || (size_t)index >= g->locals.size()) throw VmError("global variable " + std::to_string(index) + " out of range");
		return g->locals[index];
	}
	case 1:
		if (index < 0 || (size_t)index >= f.sc->locals.size())
			throw VmError("local variable " + std::to_string(index) + " out of range in script " + std::to_string(f.sc->s.number));
		return f.sc->locals[index];
	case 2:
		if (f.tempBase + index < 0 || f.tempBase + index >= kStackSize) throw VmError("temp variable out of range");
		return _stack[f.tempBase + index];
	default:
		if (f.argp + index < 0 || f.argp + index >= kStackSize) throw VmError("parameter out of range");
		return _stack[f.argp + index];
	}
}

bool Vm::findMethod(Obj *start, uint16_t selector, Obj *&owner, uint16_t &codeOff) {
	Obj *cur = start;
	for (int hops = 0; cur && hops < 64; hops++) {
		for (auto &m : cur->def->methods)
			if (m.selector == selector) { owner = cur; codeOff = m.codeOffset; return true; }
		uint16_t super = cur->props.size() > 1 ? cur->props[1].off : 0xffff;
		if (super == 0xffff) return false;
		cur = classByNumber(super);
	}
	return false;
}

int Vm::propertyIndex(Obj *o, uint16_t selector) {
	Obj *c = o->isClass ? o : classByNumber(o->props[0].off);
	if (!c) return -1;
	auto &ids = c->def->propSelectors;
	for (size_t i = 0; i < ids.size(); i++)
		if (ids[i] == selector) return (int)i;
	return -1;
}

Value Vm::makeClone(Value src) {
	Obj *o = objectAt(src);
	if (!o) throw VmError("Clone of a non-object " + describe(src));
	auto c = std::make_unique<Obj>(*o);
	c->isClass = false;
	if (c->props.size() > 2) c->props[2].off = (c->props[2].off & ~0x8000) | 0x0001; // clone flag, clear class flag
	Value v;
	v.seg = kSegClones;
	if (!_freeClones.empty()) {   // reuse a disposed slot, as the original interpreter does
		size_t i = _freeClones.back(); _freeClones.pop_back();
		_clones[i] = std::move(c);
		v.off = (uint16_t)(i + 1);
		return v;
	}
	_clones.push_back(std::move(c));
	v.off = (uint16_t)_clones.size();
	if (_clones.size() > 0xfff0) throw VmError("clone table exhausted");
	return v;
}

Value Vm::cloneObject(Value src) { return makeClone(src); }

bool Vm::respondsTo(Value v, uint16_t selector) {
	Obj *o = objectAt(v);
	if (!o) return false;
	if (propertyIndex(o, selector) >= 0) return true;
	Obj *owner = nullptr;
	uint16_t off = 0;
	return findMethod(o, selector, owner, off);
}

void Vm::disposeClone(Value v) {
	if (v.seg != kSegClones) return;
	if (Obj *o = objectAt(v)) { o->alive = false; _freeClones.push_back((size_t)v.off - 1); }
}

Value Vm::callKernel(int id, int argc, Value *argv) {
	if (id < 0 || (size_t)id >= _kernels.size()) throw VmError("kernel function id " + std::to_string(id) + " out of range");
	if (!_kernels[id] && _stubMissing) {
		std::string a = _kernelNames[id] + "(";
		for (int i = 0; i < argc; i++) a += (i ? " " : "") + describe(argv[i]);
		a += ")";
		if (_stubbed.insert(a).second && _stubbed.size() <= 200) _stubLog.push_back(a);
		return Value();
	}
	if (!_kernels[id]) {
		KernelMissing km(id, _kernelNames[id]);
		km.detail = "args:";
		for (int i = 0; i < argc; i++) km.detail += " " + describe(argv[i]);
		km.detail += "\n" + where();
		throw km;
	}
	if (_traceKernels) {
		std::string a = _kernelNames[id] + "(";
		for (int i = 0; i < argc; i++) a += (i ? " " : "") + describe(argv[i]);
		fprintf(stderr, "K %s)\n", a.c_str());
	}
	return _kernels[id](*this, argc, argv);
}

Value Vm::invokeMethod(Value self, Obj *owner, uint16_t codeOff, uint16_t selector, int argpIndex, int argc) {
	Frame f;
	f.self = self;
	f.sc = _bySeg[owner->seg];
	f.pc = codeOff;
	f.argp = argpIndex;
	f.argc = argc;
	f.tempBase = _sp;
	f.selector = selector;
	_stack[argpIndex] = I(argc);
	return run(f);
}

Value Vm::dispatch(Value target, uint16_t selector, int argpIndex, int argc, Value superStart, bool useSuper) {
	Obj *o = objectAt(target);
	if (!o) throw VmError("send of " + (selector < _selNames.size() ? _selNames[selector] : std::string("?")) + " to non-object " +
	                      describe(target) + "\n" + where());
	if (!useSuper) {
		int pi = propertyIndex(o, selector);
		if (pi >= 0 && (size_t)pi < o->props.size()) {
			if (argc == 0) return _acc = o->props[pi];
			o->props[pi] = _stack[argpIndex + 1]; // property write leaves the accumulator alone
			return _acc;
		}
	}
	Obj *start = useSuper ? objectAt(superStart) : o;
	Obj *owner = nullptr;
	uint16_t off = 0;
	if (!start || !findMethod(start, selector, owner, off))
		throw VmError("object " + describe(target) + " does not respond to selector " +
		              (selector < _selNames.size() ? _selNames[selector] : std::to_string(selector)) + "\n" + where());
	return invokeMethod(target, owner, off, selector, argpIndex, argc);
}

Value Vm::send(Value obj, const std::string &selector, const std::vector<Value> &args) {
	int id = selectorId(selector);
	if (id < 0) throw VmError("unknown selector " + selector);
	return send(obj, (uint16_t)id, args);
}

Value Vm::send(Value obj, uint16_t selector, const std::vector<Value> &args) {
	int base = _sp;
	push(I((int)args.size()));
	for (auto &a : args) push(a);
	Value r = dispatch(obj, selector, base, (int)args.size(), Value(), false);
	_sp = base;
	return r;
}

static inline uint32_t uval(const Value &v) { return v.seg ? 0x10000u + v.off : v.off; }

Value Vm::run(Frame f) {
	if (++_depth > kMaxDepth) { _depth--; throw VmError("call depth exceeded\n" + where()); }
	_frames.push_back(&f);
	struct Guard {
		Vm *vm;
		~Guard() { vm->_frames.pop_back(); vm->_depth--; }
	} guard{this};

	const int entrySp = _sp;
	const std::vector<uint8_t> &code = f.sc->s.data;
	auto u8 = [&]() -> int { if (f.pc >= code.size()) throw VmError("pc ran off the script"); return code[f.pc++]; };
	auto operand = [&](bool isByte, bool sgn) -> int {
		if (isByte) { int v = u8(); return sgn ? (int8_t)v : v; }
		int lo = u8(), hi = u8();
		int v = lo | (hi << 8);
		return sgn ? (int16_t)v : v;
	};

	for (;;) {
		if (++_insns == _insnLimit) throw VmError("instruction limit reached\n" + where());
		uint32_t opPc = f.pc;
		int byte = u8();
		const uint8_t r = (uint8_t)(byte >> 1);
		const bool isB = byte & 1;
		if (_trace) {
			char buf[96];
			snprintf(buf, sizeof(buf), "%u:%04x %s acc=%s", f.sc->s.number, opPc, opName(r) ? opName(r) : "?", describe(_acc).c_str());
			_trace(buf);
		}

		if (r >= opVarFirst) {
			int g = (r - opVarFirst) >> 2, kind = r & 3;
			int idx = operand(isB, false);
			bool indexed = (g & 3) >= 2;       // within each 4-group: plain, stack, indexed, indexed-stack
			int off = indexed ? idx + _acc.s() : idx;
			int grp = g >> 2;                  // 0 load, 1 store, 2 increment, 3 decrement
			int sub = g & 3;
			if (grp == 0) {
				Value v = variable(f, kind, off);
				if (sub & 1) push(v); else _acc = v;
			} else if (grp == 1) {
				if (sub == 0) variable(f, kind, off) = _acc;                       // sa*
				else if (sub == 1) variable(f, kind, off) = pop();                 // ss*
				else if (sub == 2) { Value v = pop(); _acc = v; variable(f, kind, off) = v; } // sai*: value from stack, index in acc
				else variable(f, kind, off) = pop();                               // ssi*
			} else {
				Value &var = variable(f, kind, off);
				var.off = (uint16_t)(var.off + (grp == 2 ? 1 : -1));
				if (sub & 1) push(var); else _acc = var;
			}
			continue;
		}

		switch (r) {
		case opBnot: _acc.off = (uint16_t)~_acc.off; _acc.seg = 0; break;
		case opAdd: {
			Value a = pop();
			if (a.isInt() && _acc.isInt()) _acc = I(a.off + _acc.off);
			else if (!a.isInt() && _acc.isInt()) { const uint16_t n = _acc.off; _acc = a; _acc.off = (uint16_t)(a.off + n); }   // pointer + number (the number was lost: 2 x the offset)
			else if (a.isInt() && !_acc.isInt()) _acc.off = (uint16_t)(a.off + _acc.off);
			else throw VmError("add of two pointers\n" + where());
			break;
		}
		case opSub: {
			Value a = pop();
			if (a.seg == _acc.seg) _acc = I(a.off - _acc.off);
			else if (_acc.isInt()) { _acc = a; _acc.off = (uint16_t)(a.off - _acc.off); }
			else throw VmError("subtract pointer from integer\n" + where());
			break;
		}
		case opMul: { Value a = pop(); _acc = I(a.s() * _acc.s()); break; }
		case opDiv: { Value a = pop(); _acc = I(_acc.s() ? a.s() / _acc.s() : 0); break; }
		case opMod: { Value a = pop(); _acc = I(_acc.s() ? a.s() % _acc.s() : 0); break; }
		case opShr: { Value a = pop(); _acc = I((uint16_t)a.off >> (_acc.off & 15)); break; }
		case opShl: { Value a = pop(); _acc = I((uint16_t)(a.off << (_acc.off & 15))); break; }
		case opXor: { Value a = pop(); _acc = I(a.off ^ _acc.off); break; }
		case opAnd: { Value a = pop(); _acc = I(a.off & _acc.off); break; }
		case opOr: { Value a = pop(); _acc = I(a.off | _acc.off); break; }
		case opNeg: _acc = I(-_acc.s()); break;
		case opNot: _acc = I(truthy(_acc) ? 0 : 1); break;
		case opEq: case opNe: case opGt: case opGe: case opLt: case opLe:
		case opUgt: case opUge: case opUlt: case opUle: {
			Value a = pop();
			bool res = false;
			switch (r) {
			case opEq: res = a == _acc; break;
			case opNe: res = a != _acc; break;
			case opGt: res = a.s() > _acc.s(); break;
			case opGe: res = a.s() >= _acc.s(); break;
			case opLt: res = a.s() < _acc.s(); break;
			case opLe: res = a.s() <= _acc.s(); break;
			// A pointer is a big unsigned number in the original (string pointers vs. text-resource numbers are told apart by "< 1000"),
			// but ours keep a small offset inside their own segment, so rank pointers above every plain number.
			case opUgt: res = uval(a) > uval(_acc); break;
			case opUge: res = uval(a) >= uval(_acc); break;
			case opUlt: res = uval(a) < uval(_acc); break;
			default: res = uval(a) <= uval(_acc); break;
			}
			_prev = _acc;
			_acc = I(res ? 1 : 0);
			break;
		}
		case opBt: { int o = operand(isB, true); if (truthy(_acc)) f.pc += o; break; }
		case opBnt: { int o = operand(isB, true); if (!truthy(_acc)) f.pc += o; break; }
		case opJmp: { int o = operand(isB, true); f.pc += o; break; }
		case opLdi: _acc = I(operand(isB, true)); break;
		case opPush: push(_acc); break;
		case opPushi: push(I(operand(isB, true))); break;
		case opToss: pop(); break;
		case opDup: { Value v = pop(); push(v); push(v); break; }
		case opLink: {
			int n = operand(isB, false);
			f.tempBase = _sp;
			for (int i = 0; i < n; i++) push(I(0));
			break;
		}
		case opCall: case opCallk: case opCallb: case opCalle: {
			int a = 0, b2 = 0;
			if (r == opCall) a = operand(isB, true);
			else a = operand(isB, false);
			if (r == opCalle) b2 = operand(isB, false);
			int argBytes = u8();
			int argc = argBytes / 2 + _rest;
			_rest = 0;
			int argp = _sp - argc - 1;
			if (argp < 0) throw VmError("call frame underflow\n" + where());
			_stack[argp] = I(argc);
			if (r == opCallk) {
				if (a < 0 || (size_t)a >= _kernels.size()) throw VmError("kernel function id " + std::to_string(a) + " out of range\n" + where());
				_acc = callKernel(a, argc, &_stack[argp + 1]);
			} else {
				Frame nf;
				nf.self = f.self;
				nf.argp = argp;
				nf.argc = argc;
				nf.tempBase = _sp;
				nf.selector = f.selector;
				if (r == opCall) { nf.sc = f.sc; nf.pc = (uint32_t)((int)f.pc + a); }
				else {
					ScriptRT *t = r == opCallb ? _byNumber.at(0) : gameLoadScript((uint16_t)a);
					int entry = r == opCallb ? a : b2;
					if ((size_t)entry >= t->s.exports.size()) throw VmError("export " + std::to_string(entry) + " missing in script " + std::to_string(t->s.number));
					nf.sc = t;
					nf.pc = t->s.exports[entry];
				}
				_acc = run(nf);
			}
			_sp = argp;
			break;
		}
		case opRet:
			_sp = entrySp;
			return _acc;
		case opSend: case opSelf: case opSuper: {
			Value target = f.self;
			Value superCls;
			bool useSuper = false;
			if (r == opSend) target = _acc;
			if (r == opSuper) {
				int cls = operand(isB, false);
				Obj *c = gameClass((uint16_t)cls);
				if (!c) throw VmError("super of unknown class " + std::to_string(cls) + "\n" + where());
				superCls = objectValue(c);
				useSuper = true;
			}
			int argBytes = u8();
			int total = argBytes / 2 + _rest;
			int rest = _rest;
			_rest = 0;
			int base = _sp - total;
			if (base < 0) throw VmError("send frame underflow\n" + where());
			int p = base, end = _sp;
			while (p < end) {
				uint16_t sel = _stack[p].off;
				int argcSlot = p + 1;
				int argc = _stack[argcSlot].off;
				if (p + 2 + argc + rest == end) { argc += rest; _stack[argcSlot] = I(argc); }
				_acc = dispatch(target, sel, argcSlot, argc, superCls, useSuper);
				p += 2 + argc;
			}
			_sp = base;
			break;
		}
		case opClass: {
			int n = operand(isB, false);
			Obj *c = gameClass((uint16_t)n);
			if (!c) throw VmError("unknown class " + std::to_string(n) + "\n" + where());
			_acc = objectValue(c);
			break;
		}
		case opRest: {
			int n = operand(isB, false);
			_rest = std::max(f.argc - n + 1, 0);
			for (int i = n; i <= f.argc; i++) push(_stack[f.argp + i]);
			break;
		}
		case opLea: {
			int a = operand(isB, false), idx = operand(isB, false);
			int kind = (a >> 1) & 3;
			int i = idx + ((a & 0x10) ? _acc.s() : 0);
			Value v;
			if (kind == 2) { v.seg = kSegStack; v.off = (uint16_t)((f.tempBase + i) * 2); }
			else if (kind == 3) { v.seg = kSegStack; v.off = (uint16_t)((f.argp + i) * 2); }
			else if (kind == 1) { v.seg = f.sc->seg | kLocalsFlag; v.off = (uint16_t)(i * 2); }
			else { v.seg = _byNumber.at(0)->seg | kLocalsFlag; v.off = (uint16_t)(i * 2); }
			_acc = v;
			break;
		}
		case opSelfID: _acc = f.self; break;
		case opPprev: push(_prev); break;
		case opPToa: case opATop: case opPTos: case opSTop: case opIpToa: case opDpToa: case opIpTos: case opDpTos: {
			int boff = operand(isB, false);
			Obj *o = objectAt(f.self);
			if (!o || (size_t)(boff / 2) >= o->props.size()) throw VmError("property access out of range\n" + where());
			Value &p = o->props[boff / 2];
			switch (r) {
			case opPToa: _acc = p; break;
			case opATop: p = _acc; break;
			case opPTos: push(p); break;
			case opSTop: p = pop(); break;
			case opIpToa: p.off++; _acc = p; break;
			case opDpToa: p.off--; _acc = p; break;
			case opIpTos: p.off++; push(p); break;
			default: p.off--; push(p); break;
			}
			break;
		}
		case opLofsa: case opLofss: {
			Value v;
			v.seg = f.sc->seg;
			v.off = (uint16_t)operand(isB, false);
			// The CD build stores absolute script offsets, the floppy build offsets relative to the next
			// instruction. The first operand that lands on an object start settles which one this game uses.
			if (_lofsMode == 0) {
				Value rel = v; rel.off = (uint16_t)(v.off + f.pc);
				bool a = objectAt(v) != nullptr, b = objectAt(rel) != nullptr;
				if (a != b) _lofsMode = a ? 1 : 2;
			}
			if (_lofsMode == 2) v.off = (uint16_t)(v.off + f.pc);
			if (r == opLofsa) _acc = v; else push(v);
			break;
		}
		case opPush0: push(I(0)); break;
		case opPush1: push(I(1)); break;
		case opPush2: push(I(2)); break;
		case opPushSelf: push(f.self); break;
		case opLine: operand(isB, false); break;
		default:
			throw VmError("illegal opcode " + std::to_string(byte) + " at script " + std::to_string(f.sc->s.number) + ":" +
			              std::to_string(opPc));
		}
	}
}

} // namespace jones
