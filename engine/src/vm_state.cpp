// Saved-game support: serializing and restoring the VM's data.
#include "vm.h"
#include <cstring>

namespace jones {
namespace {
const uint16_t kSegClones = 1, kFirstScriptSeg = 3;
const char kMagic[8] = {'J', 'S', 'A', 'V', 'E', '0', '0', '1'};

struct W {
	std::vector<uint8_t> &o;
	void u8(unsigned v) { o.push_back((uint8_t)v); }
	void u16(unsigned v) { o.push_back(v & 255); o.push_back((v >> 8) & 255); }
	void u32(uint32_t v) { u16(v & 0xffff); u16(v >> 16); }
	void val(Value v) { u16(v.seg); u16(v.off); }
	void blob(const std::vector<uint8_t> &b) { u32((uint32_t)b.size()); o.insert(o.end(), b.begin(), b.end()); }
};
struct R {
	const uint8_t *&p; const uint8_t *end; bool ok = true;
	bool need(size_t n) { if ((size_t)(end - p) < n) { ok = false; return false; } return true; }
	unsigned u8() { if (!need(1)) return 0; return *p++; }
	unsigned u16() { if (!need(2)) return 0; unsigned v = p[0] | (p[1] << 8); p += 2; return v; }
	uint32_t u32() { unsigned lo = u16(); unsigned hi = u16(); return lo | (hi << 16); }
	Value val() { Value v; v.seg = (uint16_t)u16(); v.off = (uint16_t)u16(); return v; }
};
} // namespace

Value &Vm::global(int i) {
	ScriptRT *s0 = loadScript(0);
	if (i < 0 || (size_t)i >= s0->locals.size()) throw VmError("global variable out of range");
	return s0->locals[(size_t)i];
}

Value Vm::callKernelByName(const std::string &name, const std::vector<Value> &args) {
	for (size_t i = 0; i < _kernelNames.size(); i++)
		if (_kernelNames[i] == name) { std::vector<Value> a = args; return callKernel((int)i, (int)a.size(), a.data()); }
	throw VmError("no such kernel function: " + name);
}

std::vector<uint8_t> Vm::saveState() {
	std::vector<uint8_t> out;
	W w{out};
	out.insert(out.end(), kMagic, kMagic + 8);
	w.u8((unsigned)_lofsMode);
	w.blob(_mem);
	// scripts, in segment order, so a restore reloads them to the same segment numbers
	std::vector<ScriptRT *> scripts;
	for (size_t s = kFirstScriptSeg; s < _bySeg.size(); s++) if (_bySeg[s]) scripts.push_back(_bySeg[s]);
	w.u16((unsigned)scripts.size());
	for (ScriptRT *sc : scripts) {
		w.u16(sc->s.number);
		w.u16(sc->seg);
		w.u16((unsigned)sc->locals.size());
		for (Value v : sc->locals) w.val(v);
		w.blob(sc->s.data);
		w.u16((unsigned)sc->objs.size());
		for (auto &kv : sc->objs) {
			w.u16(kv.first);
			w.u8(kv.second->alive);
			w.u16((unsigned)kv.second->props.size());
			for (Value v : kv.second->props) w.val(v);
		}
	}
	w.u32((uint32_t)_clones.size());
	for (auto &c : _clones) {
		w.u8(c->alive); w.u8(c->isClass);
		w.u16(c->seg);
		const ScriptRT *owner = c->seg < _bySeg.size() ? _bySeg[c->seg] : nullptr;
		int idx = -1;
		if (owner && c->def) idx = (int)(c->def - owner->s.objects.data());
		w.u16((unsigned)(idx + 1));
		w.u16((unsigned)c->props.size());
		for (Value v : c->props) w.val(v);
	}
	w.u32((uint32_t)_freeClones.size());
	for (size_t f : _freeClones) w.u32((uint32_t)f);
	w.u16((unsigned)_providers.size());
	for (auto &pr : _providers) {
		std::vector<uint8_t> blob;
		pr.save(blob);
		w.blob(blob);
	}
	w.u16((unsigned)_disposed.size());   // (appended: older saves end before it, older builds ignore it)
	for (uint16_t n : _disposed) w.u16(n);
	return out;
}

bool Vm::loadState(const std::vector<uint8_t> &data, std::string *err) {
	auto fail = [&](const char *m) { if (err) *err = m; return false; };
	const uint8_t *p = data.data(), *end = p + data.size();
	if (data.size() < 8 || memcmp(p, kMagic, 8)) return fail("not a saved game");
	p += 8;
	R r{p, end};
	_lofsMode = (int)r.u8();
	std::vector<uint8_t> mem;
	{ uint32_t n = r.u32(); if (!r.need(n)) return fail("truncated"); mem.assign(p, p + n); p += n; }
	unsigned nScripts = r.u16();
	struct Pending { ScriptRT *sc; std::vector<Value> locals; std::vector<uint8_t> data; };
	std::vector<Pending> pend;
	struct ObjRec { uint16_t seg, off; bool alive; std::vector<Value> props; };
	std::vector<ObjRec> objs;
	for (unsigned i = 0; i < nScripts && r.ok; i++) {
		unsigned number = r.u16(), seg = r.u16(), nl = r.u16();
		ScriptRT *sc = nullptr;
		try { sc = loadScript((uint16_t)number); } catch (const VmError &) { return fail("a script of the saved game is missing from these game files"); }
		if (sc->seg != seg) return fail("script load order differs");
		Pending pd{sc, {}, {}};
		for (unsigned k = 0; k < nl; k++) pd.locals.push_back(r.val());
		uint32_t n = r.u32();
		if (!r.need(n)) return fail("truncated");
		pd.data.assign(p, p + n); p += n;
		if (pd.data.size() != sc->s.data.size()) return fail("script data differs");
		unsigned no = r.u16();
		for (unsigned k = 0; k < no && r.ok; k++) {
			ObjRec o; o.seg = (uint16_t)seg; o.off = (uint16_t)r.u16(); o.alive = r.u8();
			unsigned np = r.u16();
			for (unsigned q = 0; q < np; q++) o.props.push_back(r.val());
			objs.push_back(std::move(o));
		}
		pend.push_back(std::move(pd));
	}
	std::vector<std::unique_ptr<Obj>> clones;
	uint32_t nc = r.u32();
	for (uint32_t i = 0; i < nc && r.ok; i++) {
		auto c = std::make_unique<Obj>();
		c->alive = r.u8(); c->isClass = r.u8();
		c->seg = (uint16_t)r.u16();
		int idx = (int)r.u16() - 1;
		const ScriptRT *owner = c->seg < _bySeg.size() ? _bySeg[c->seg] : nullptr;
		if (idx >= 0) {
			if (!owner || (size_t)idx >= owner->s.objects.size()) return fail("clone refers to a missing object");
			c->def = &owner->s.objects[(size_t)idx];
		}
		unsigned np = r.u16();
		for (unsigned q = 0; q < np; q++) c->props.push_back(r.val());
		clones.push_back(std::move(c));
	}
	std::vector<size_t> freeClones;
	uint32_t nf = r.u32();
	for (uint32_t i = 0; i < nf && r.ok; i++) freeClones.push_back(r.u32());
	unsigned np = r.u16();
	std::vector<std::vector<uint8_t>> blobs;
	for (unsigned i = 0; i < np && r.ok; i++) {
		uint32_t n = r.u32();
		if (!r.need(n)) return fail("truncated");
		blobs.emplace_back(p, p + n); p += n;
	}
	// Older saves have fewer provider blobs (new kinds of state are only ever appended): the missing ones keep their defaults.
	if (!r.ok || np > _providers.size()) return fail("saved game is damaged or from another version");
	std::set<uint16_t> disposed;
	if (p < end) { unsigned nd = r.u16(); for (unsigned i = 0; i < nd && r.ok; i++) disposed.insert((uint16_t)r.u16()); }
	if (!r.ok) return fail("saved game is damaged or from another version");
	// commit
	_mem = std::move(mem);
	for (auto &pd : pend) { pd.sc->locals = std::move(pd.locals); pd.sc->s.data = std::move(pd.data); }
	for (auto &o : objs) {
		auto &m = _bySeg[o.seg]->objs;
		auto it = m.find(o.off);
		if (it == m.end()) continue;
		it->second->props = std::move(o.props);
		it->second->alive = o.alive;
	}
	_clones = std::move(clones);
	_disposed = std::move(disposed);
	_freeClones = std::move(freeClones);
	for (unsigned i = 0; i < np; i++) {
		const uint8_t *bp = blobs[i].data();
		_providers[i].load(bp, bp + blobs[i].size());
	}
	return true;
}

} // namespace jones
