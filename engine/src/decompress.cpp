#include "decompress.h"
#include <cstring>

namespace jones {

namespace {

// Reads multi-bit codes most-significant-bit first (LZW in these SCI1 volumes).
struct CodesMSB {
	const uint8_t *p; size_t n; size_t pos = 0; uint32_t acc = 0; int cnt = 0;
	CodesMSB(const uint8_t *s, size_t len) : p(s), n(len) {}
	// returns -1 at end of input
	int get(int bits) {
		while (cnt < bits) {
			if (pos >= n) return -1;
			acc = (acc << 8) | p[pos++];
			cnt += 8;
		}
		int v = (int)((acc >> (cnt - bits)) & ((1u << bits) - 1));
		cnt -= bits;
		acc &= (1u << cnt) - 1;
		return v;
	}
};

// Reads bits most-significant-first (Huffman).
struct BitsMSB {
	const uint8_t *p; size_t n; size_t pos = 0; int bit = 7;
	BitsMSB(const uint8_t *s, size_t len) : p(s), n(len) {}
	int get1() {
		if (pos >= n) return -1;
		int v = (p[pos] >> bit) & 1;
		if (--bit < 0) { bit = 7; pos++; }
		return v;
	}
	int get8() {
		int v = 0;
		for (int i = 0; i < 8; i++) {
			int b = get1();
			if (b < 0) return -1;
			v = (v << 1) | b;
		}
		return v;
	}
};

} // namespace

bool lzwDecode(const uint8_t *src, size_t n, size_t outSize, std::vector<uint8_t> &out,
               std::string &err, bool earlyChange) {
	const int kReset = 0x100, kEnd = 0x101, kFirst = 0x102, kMaxBits = 12;
	out.clear();
	out.reserve(outSize);
	// Dictionary entry = (prefix code, appended byte). Strings are rebuilt backwards.
	std::vector<int> prefix(1 << kMaxBits);
	std::vector<uint8_t> suffix(1 << kMaxBits);
	std::vector<uint8_t> tmp;
	CodesMSB in(src, n);
	int bits = 9, next = kFirst, old = -1;

	auto expand = [&](int code) {
		tmp.clear();
		while (code >= 0x100) { tmp.push_back(suffix[code]); code = prefix[code]; }
		tmp.push_back((uint8_t)code);
	};

	while (out.size() < outSize) {
		int code = in.get(bits);
		if (code < 0) { err = "lzw: ran out of input"; return false; }
		if (code == kEnd) break;
		if (code == kReset) { bits = 9; next = kFirst; old = -1; continue; }
		if (old < 0) {
			if (code >= 0x100) { err = "lzw: first code after reset is not a literal"; return false; }
			out.push_back((uint8_t)code);
			old = code;
			continue;
		}
		uint8_t first;
		if (code < next) {
			expand(code);
			first = tmp.back();
		} else if (code == next) {
			expand(old);
			first = tmp.back();
			tmp.insert(tmp.begin(), first); // old + first(old)
		} else {
			err = "lzw: code beyond dictionary";
			return false;
		}
		for (size_t i = tmp.size(); i-- > 0;) out.push_back(tmp[i]);
		if (next < (1 << kMaxBits)) {
			prefix[next] = old;
			suffix[next] = first;
			next++;
		}
		int limit = earlyChange ? next + 1 : next;
		if (limit >= (1 << bits) && bits < kMaxBits) bits++;
		old = code;
	}
	if (out.size() != outSize) {
		err = "lzw: produced " + std::to_string(out.size()) + " bytes, expected " + std::to_string(outSize);
		return false;
	}
	return true;
}

bool huffmanDecode(const uint8_t *src, size_t n, size_t outSize, std::vector<uint8_t> &out,
                   std::string &err) {
	out.clear();
	out.reserve(outSize);
	if (n < 2) { err = "huffman: truncated header"; return false; }
	const size_t numNodes = src[0];
	const int terminator = src[1] | 0x100;
	if (n < 2 + numNodes * 2) { err = "huffman: truncated tree"; return false; }
	struct Node { uint8_t value, left, right; };
	std::vector<Node> nodes(numNodes);
	for (size_t i = 0; i < numNodes; i++) {
		nodes[i].value = src[2 + i * 2];
		uint8_t s = src[3 + i * 2];
		nodes[i].left = s >> 4;
		nodes[i].right = s & 0x0f;
	}
	BitsMSB in(src + 2 + numNodes * 2, n - 2 - numNodes * 2);

	while (out.size() < outSize) {
		size_t cur = 0;
		int sym = -1;
		for (;;) {
			if (cur >= numNodes) { err = "huffman: node index out of range"; return false; }
			const Node &nd = nodes[cur];
			if (nd.left == 0) { sym = nd.value; break; } // leaf
			int b = in.get1();
			if (b < 0) { err = "huffman: ran out of input"; return false; }
			size_t step;
			if (b) {
				step = nd.right;
				if (step == 0) { // escape: literal byte follows
					int lit = in.get8();
					if (lit < 0) { err = "huffman: ran out of input"; return false; }
					sym = lit | 0x100;
					break;
				}
			} else {
				step = nd.left;
			}
			cur += step;
		}
		if (sym == terminator) break;
		out.push_back((uint8_t)sym);
	}
	if (out.size() != outSize) {
		err = "huffman: produced " + std::to_string(out.size()) + " bytes, expected " + std::to_string(outSize);
		return false;
	}
	return true;
}

bool decompress(uint16_t method, const uint8_t *src, size_t n, size_t outSize,
                std::vector<uint8_t> &out, std::string &err) {
	switch (method) {
	case 0:
		if (n < outSize) { err = "stored: payload shorter than unpacked size"; return false; }
		out.assign(src, src + outSize);
		return true;
	case 1: // in these SCI1 volumes method 1 is Huffman and method 2 is LZW (SCI0 had them the other way round)
		return huffmanDecode(src, n, outSize, out, err);
	case 2:
		return lzwDecode(src, n, outSize, out, err, true);
	default:
		err = "unsupported compression method " + std::to_string(method);
		return false;
	}
}

} // namespace jones
