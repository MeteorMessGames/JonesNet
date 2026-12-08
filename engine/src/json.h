// Minimal JSON value, parser and writer (enough for the multiplayer API).
#pragma once
#include <cstdio>
#include <cstdlib>
#include <string>
#include <utility>
#include <vector>

namespace jones {

struct Json {
	enum Type { Null, Bool, Num, Str, Arr, Obj } type = Null;
	bool b = false;
	double n = 0;
	std::string s;
	std::vector<Json> a;
	std::vector<std::pair<std::string, Json>> o;

	static const Json &none() { static const Json j; return j; }
	const Json &operator[](const std::string &k) const {
		for (auto &kv : o) if (kv.first == k) return kv.second;
		return none();
	}
	const Json &operator[](size_t i) const { return i < a.size() ? a[i] : none(); }
	size_t size() const { return type == Arr ? a.size() : o.size(); }
	std::string str(const std::string &def = "") const { return type == Str ? s : def; }
	int num(int def = 0) const { return type == Num ? (int)n : def; }
	bool boolean(bool def = false) const { return type == Bool ? b : def; }
	bool isNull() const { return type == Null; }

	static std::string quote(const std::string &v) {
		std::string r = "\"";
		for (unsigned char c : v) {
			if (c == '"') r += "\\\"";
			else if (c == '\\') r += "\\\\";
			else if (c < 0x20) { char b[8]; snprintf(b, sizeof b, "\\u%04x", c); r += b; }
			else r += (char)c;
		}
		return r + "\"";
	}

	// Parses `text`; returns Null and sets *ok=false on malformed input.
	static Json parse(const std::string &text, bool *ok = nullptr) {
		size_t p = 0;
		Json j;
		bool good = value(text, p, j, 0);
		skip(text, p);
		if (good && p != text.size()) good = false;
		if (ok) *ok = good;
		return good ? j : Json();
	}

private:
	static void skip(const std::string &t, size_t &p) { while (p < t.size() && (t[p] == ' ' || t[p] == '\n' || t[p] == '\r' || t[p] == '\t')) p++; }
	static bool str4(const std::string &t, size_t &p, unsigned &u) {
		if (p + 4 > t.size()) return false;
		u = 0;
		for (int i = 0; i < 4; i++) {
			char c = t[p++];
			u <<= 4;
			if (c >= '0' && c <= '9') u |= c - '0';
			else if (c >= 'a' && c <= 'f') u |= c - 'a' + 10;
			else if (c >= 'A' && c <= 'F') u |= c - 'A' + 10;
			else return false;
		}
		return true;
	}
	static void utf8(std::string &o, unsigned u) {
		if (u < 0x80) o += (char)u;
		else if (u < 0x800) { o += (char)(0xc0 | (u >> 6)); o += (char)(0x80 | (u & 63)); }
		else { o += (char)(0xe0 | (u >> 12)); o += (char)(0x80 | ((u >> 6) & 63)); o += (char)(0x80 | (u & 63)); }
	}
	static bool string(const std::string &t, size_t &p, std::string &out) {
		if (p >= t.size() || t[p] != '"') return false;
		p++;
		while (p < t.size()) {
			char c = t[p++];
			if (c == '"') return true;
			if (c != '\\') { out += c; continue; }
			if (p >= t.size()) return false;
			char e = t[p++];
			switch (e) {
			case 'n': out += '\n'; break;
			case 't': out += '\t'; break;
			case 'r': out += '\r'; break;
			case 'b': out += '\b'; break;
			case 'f': out += '\f'; break;
			case 'u': { unsigned u; if (!str4(t, p, u)) return false; utf8(out, u); break; }
			default: out += e;
			}
		}
		return false;
	}
	static bool value(const std::string &t, size_t &p, Json &j, int depth) {
		if (depth > 32) return false;
		skip(t, p);
		if (p >= t.size()) return false;
		char c = t[p];
		if (c == '{') {
			j.type = Obj; p++; skip(t, p);
			if (p < t.size() && t[p] == '}') { p++; return true; }
			for (;;) {
				skip(t, p);
				std::string k;
				if (!string(t, p, k)) return false;
				skip(t, p);
				if (p >= t.size() || t[p++] != ':') return false;
				Json v;
				if (!value(t, p, v, depth + 1)) return false;
				j.o.emplace_back(k, std::move(v));
				skip(t, p);
				if (p >= t.size()) return false;
				if (t[p] == ',') { p++; continue; }
				if (t[p] == '}') { p++; return true; }
				return false;
			}
		}
		if (c == '[') {
			j.type = Arr; p++; skip(t, p);
			if (p < t.size() && t[p] == ']') { p++; return true; }
			for (;;) {
				Json v;
				if (!value(t, p, v, depth + 1)) return false;
				j.a.push_back(std::move(v));
				skip(t, p);
				if (p >= t.size()) return false;
				if (t[p] == ',') { p++; continue; }
				if (t[p] == ']') { p++; return true; }
				return false;
			}
		}
		if (c == '"') { j.type = Str; return string(t, p, j.s); }
		if (t.compare(p, 4, "true") == 0) { j.type = Bool; j.b = true; p += 4; return true; }
		if (t.compare(p, 5, "false") == 0) { j.type = Bool; p += 5; return true; }
		if (t.compare(p, 4, "null") == 0) { p += 4; return true; }
		char *end = nullptr;
		double d = strtod(t.c_str() + p, &end);
		if (end == t.c_str() + p) return false;
		j.type = Num; j.n = d; p = (size_t)(end - t.c_str());
		return true;
	}
};

} // namespace jones
