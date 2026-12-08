// Non-graphical kernel functions: lists and nodes, math, time, strings.
#include "kernels.h"
#include <chrono>
#include <cmath>
#include <cstring>
#include <ctime>
#include <memory>
#include <random>

namespace jones {
namespace {

// Lists live in the VM's scratch memory. A node is 16 bytes {pred, succ, key, value}, a list 8 bytes
// {head, tail}; each field is a 4-byte Value (segment, offset). Freed nodes and lists are recycled
// because scratch memory addresses are only 16 bits wide.
struct ListHeap {
	std::vector<Value> freeNodes, freeLists;
};

Value rd(Vm &v, Value base, int at) {
	Value r;
	if (const uint8_t *p = v.bytes(base)) {
		p += at;
		r.seg = (uint16_t)(p[0] | (p[1] << 8));
		r.off = (uint16_t)(p[2] | (p[3] << 8));
	}
	return r;
}
void wr(Vm &v, Value base, int at, Value x) {
	if (uint8_t *p = v.bytes(base)) {
		p += at;
		p[0] = x.seg & 0xff; p[1] = x.seg >> 8; p[2] = x.off & 0xff; p[3] = x.off >> 8;
	}
}
enum { PRED = 0, SUCC = 4, KEY = 8, VAL = 12, HEAD = 0, TAIL = 4 };

Value allocFrom(Vm &v, std::vector<Value> &pool, size_t n) {
	Value r;
	if (!pool.empty()) { r = pool.back(); pool.pop_back(); std::memset(v.bytes(r), 0, n); }
	else r = v.allocBytes(n);
	return r;
}

} // namespace

std::vector<Value> listValues(Vm &vm, Value list) {
	std::vector<Value> out;
	if (list.isZero()) return out;
	for (Value n = rd(vm, list, HEAD); !n.isZero() && out.size() < 4096; n = rd(vm, n, SUCC)) out.push_back(rd(vm, n, VAL));
	return out;
}

void registerCoreKernels(Vm &vm) {
	auto heap = std::make_shared<ListHeap>();
	auto fresh = [](Value x) { return x.isZero(); };
	// Recycled list/node addresses are part of a saved game.
	vm.addStateProvider([heap](std::vector<uint8_t> &out) {
		for (auto *pool : {&heap->freeNodes, &heap->freeLists}) {
			uint32_t n = (uint32_t)pool->size();
			for (int i = 0; i < 4; i++) out.push_back((n >> (8 * i)) & 255);
			for (Value v : *pool) { out.push_back(v.seg & 255); out.push_back(v.seg >> 8); out.push_back(v.off & 255); out.push_back(v.off >> 8); }
		}
	}, [heap](const uint8_t *&p, const uint8_t *end) {
		for (auto *pool : {&heap->freeNodes, &heap->freeLists}) {
			pool->clear();
			if (end - p < 4) return;
			uint32_t n = p[0] | (p[1] << 8) | (p[2] << 16) | ((uint32_t)p[3] << 24);
			p += 4;
			for (uint32_t i = 0; i < n && end - p >= 4; i++, p += 4) { Value v; v.seg = (uint16_t)(p[0] | (p[1] << 8)); v.off = (uint16_t)(p[2] | (p[3] << 8)); pool->push_back(v); }
		}
	});

	// --- lists ---
	vm.setKernel("NewList", [heap](Vm &v, int, Value *) { return allocFrom(v, heap->freeLists, 8); });
	vm.setKernel("DisposeList", [heap](Vm &v, int, Value *a) {
		if (a[0].isZero()) return Value();
		for (Value n = rd(v, a[0], HEAD); !n.isZero();) { Value nx = rd(v, n, SUCC); heap->freeNodes.push_back(n); n = nx; }
		heap->freeLists.push_back(a[0]);
		return Value();
	});
	vm.setKernel("NewNode", [heap](Vm &v, int, Value *a) {
		Value n = allocFrom(v, heap->freeNodes, 16);
		wr(v, n, VAL, a[0]);
		wr(v, n, KEY, a[1]);
		return n;
	});
	vm.setKernel("FirstNode", [fresh](Vm &v, int, Value *a) { return fresh(a[0]) ? Value() : rd(v, a[0], HEAD); });
	vm.setKernel("LastNode", [fresh](Vm &v, int, Value *a) { return fresh(a[0]) ? Value() : rd(v, a[0], TAIL); });
	vm.setKernel("EmptyList", [fresh](Vm &v, int, Value *a) { return I(fresh(a[0]) || rd(v, a[0], HEAD).isZero() ? 1 : 0); });
	vm.setKernel("NextNode", [fresh](Vm &v, int, Value *a) { return fresh(a[0]) ? Value() : rd(v, a[0], SUCC); });
	vm.setKernel("PrevNode", [fresh](Vm &v, int, Value *a) { return fresh(a[0]) ? Value() : rd(v, a[0], PRED); });
	vm.setKernel("NodeValue", [fresh](Vm &v, int, Value *a) { return fresh(a[0]) ? Value() : rd(v, a[0], VAL); });
	vm.setKernel("AddToFront", [](Vm &v, int, Value *a) {
		Value head = rd(v, a[0], HEAD);
		wr(v, a[1], PRED, Value());
		wr(v, a[1], SUCC, head);
		if (!head.isZero()) wr(v, head, PRED, a[1]); else wr(v, a[0], TAIL, a[1]);
		wr(v, a[0], HEAD, a[1]);
		return a[1];
	});
	vm.setKernel("AddToEnd", [](Vm &v, int, Value *a) {
		Value tail = rd(v, a[0], TAIL);
		wr(v, a[1], SUCC, Value());
		wr(v, a[1], PRED, tail);
		if (!tail.isZero()) wr(v, tail, SUCC, a[1]); else wr(v, a[0], HEAD, a[1]);
		wr(v, a[0], TAIL, a[1]);
		return a[1];
	});
	vm.setKernel("AddAfter", [](Vm &v, int, Value *a) { // (list, afterNode, newNode)
		Value after = a[1], n = a[2];
		Value nx = rd(v, after, SUCC);
		wr(v, n, PRED, after);
		wr(v, n, SUCC, nx);
		wr(v, after, SUCC, n);
		if (!nx.isZero()) wr(v, nx, PRED, n); else wr(v, a[0], TAIL, n);
		return n;
	});
	vm.setKernel("FindKey", [fresh](Vm &v, int, Value *a) {
		if (fresh(a[0])) return Value();
		for (Value n = rd(v, a[0], HEAD); !n.isZero(); n = rd(v, n, SUCC))
			if (rd(v, n, KEY) == a[1]) return n;
		return Value();
	});
	vm.setKernel("DeleteKey", [heap, fresh](Vm &v, int, Value *a) {
		if (fresh(a[0])) return I(0);
		for (Value n = rd(v, a[0], HEAD); !n.isZero(); n = rd(v, n, SUCC)) {
			if (!(rd(v, n, KEY) == a[1])) continue;
			Value p = rd(v, n, PRED), s = rd(v, n, SUCC);
			if (!p.isZero()) wr(v, p, SUCC, s); else wr(v, a[0], HEAD, s);
			if (!s.isZero()) wr(v, s, PRED, p); else wr(v, a[0], TAIL, p);
			heap->freeNodes.push_back(n);
			return I(1);
		}
		return I(0);
	});

	// --- math ---
	auto rng = std::make_shared<std::mt19937>(0x4a6f6e65u);
	vm.setKernel("Random", [rng](Vm &, int argc, Value *a) {
		if (argc < 2) return I(0);
		int lo = a[0].s(), hi = a[1].s();
		if (hi < lo) std::swap(lo, hi);
		return I(lo + (int)((*rng)() % (unsigned)(hi - lo + 1)));
	});
	vm.setKernel("Abs", [](Vm &, int, Value *a) { return I(std::abs((int)a[0].s())); });
	vm.setKernel("Sqrt", [](Vm &, int, Value *a) { return I((int)std::sqrt((double)(uint16_t)a[0].off)); });
	vm.setKernel("GetAngle", [](Vm &, int, Value *a) {
		double dx = a[2].s() - a[0].s(), dy = a[3].s() - a[1].s();
		if (dx == 0 && dy == 0) return I(0);
		double deg = std::atan2(dx, -dy) * 180.0 / M_PI;
		if (deg < 0) deg += 360.0;
		return I((int)std::lround(deg) % 360);
	});
	vm.setKernel("GetDistance", [](Vm &, int, Value *a) {
		double dx = a[2].s() - a[0].s(), dy = a[3].s() - a[1].s();
		return I((int)std::lround(std::sqrt(dx * dx + dy * dy)));
	});
	auto trig = [&](const char *name, bool sine, bool mult) {
		vm.setKernel(name, [sine, mult](Vm &, int, Value *a) {
			double r = (double)a[0].s() * M_PI / 180.0, f = sine ? std::sin(r) : std::cos(r);
			if (mult) return I((int)std::lround(f * a[1].s()));
			if (std::fabs(f) < 1e-9) return I(0x7fff);
			return I((int)std::lround((double)a[1].s() / f));
		});
	};
	trig("SinMult", true, true);
	trig("CosMult", false, true);
	trig("SinDiv", true, false);
	trig("CosDiv", false, false);

	// --- time ---
	auto start = std::chrono::steady_clock::now();
	vm.setKernel("GetTime", [start](Vm &, int argc, Value *a) {
		int mode = argc ? a[0].s() : 0;
		if (mode == 0) {
			auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start).count();
			return I((int)((ms * 60 / 1000) & 0xffff));
		}
		std::time_t t = std::time(nullptr);
		std::tm tm = *std::localtime(&t);
		if (mode == 1) return I((tm.tm_hour << 11) | (tm.tm_min << 5) | (tm.tm_sec / 2));
		return I(((tm.tm_year + 1900 - 1980) << 9) | ((tm.tm_mon + 1) << 5) | tm.tm_mday);
	});

	// --- strings (byte accessors, since strings may live in stack or locals cells) ---
	vm.setKernel("StrLen", [](Vm &v, int, Value *a) { return I((int)v.readString(a[0]).size()); });
	vm.setKernel("StrEnd", [](Vm &v, int, Value *a) { Value r = a[0]; r.off += (uint16_t)v.readString(a[0]).size(); return r; });
	vm.setKernel("StrCpy", [](Vm &v, int argc, Value *a) {
		std::string s = v.readString(a[1]);
		if (argc > 2 && a[2].s() >= 0) { size_t n = (size_t)a[2].s(); s = s.substr(0, n); v.writeString(a[0], s); }
		else v.writeString(a[0], s);
		return a[0];
	});
	vm.setKernel("StrCat", [](Vm &v, int, Value *a) {
		std::string d = v.readString(a[0]);
		Value end = a[0]; end.off += (uint16_t)d.size();
		v.writeString(end, v.readString(a[1]));
		return a[0];
	});
	vm.setKernel("StrCmp", [](Vm &v, int argc, Value *a) {
		std::string x = v.readString(a[0]), y = v.readString(a[1]);
		int r = argc > 2 ? x.compare(0, (size_t)a[2].s(), y, 0, (size_t)a[2].s()) : x.compare(y);
		return I(r < 0 ? -1 : r > 0 ? 1 : 0);
	});
	vm.setKernel("StrAt", [](Vm &v, int argc, Value *a) {
		int old = v.getByte(a[0], a[1].s());
		if (argc > 2) v.setByte(a[0], a[1].s(), a[2].off & 0xff);
		return I(old);
	});
}

} // namespace jones
