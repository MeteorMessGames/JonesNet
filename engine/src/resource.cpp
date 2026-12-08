#include "resource.h"
#include "decompress.h"
#include <algorithm>
#include <cctype>
#include <cstdio>
#include <dirent.h>
#include <sys/stat.h>

namespace jones {

static std::string lower(std::string s) {
	for (auto &c : s) c = (char)std::tolower((unsigned char)c);
	return s;
}

const char *resTypeName(uint8_t t) {
	static const char *n[] = {"view", "pic", "script", "text", "sound", "memory", "vocab", "font",
	                          "cursor", "patch", "bitmap", "palette", "cdaudio", "audio", "sync",
	                          "message", "map", "heap"};
	return t < sizeof(n) / sizeof(n[0]) ? n[t] : "?";
}

std::string ResourceManager::findFile(const std::string &name) const {
	DIR *d = opendir(_dir.c_str());
	if (!d) return "";
	std::string want = lower(name), found;
	while (dirent *e = readdir(d)) {
		if (lower(e->d_name) == want) { found = _dir + "/" + e->d_name; break; }
	}
	closedir(d);
	return found;
}

static bool readFile(const std::string &path, std::vector<uint8_t> &out) {
	FILE *f = fopen(path.c_str(), "rb");
	if (!f) return false;
	fseek(f, 0, SEEK_END);
	long n = ftell(f);
	fseek(f, 0, SEEK_SET);
	out.resize(n > 0 ? (size_t)n : 0);
	size_t got = n > 0 ? fread(out.data(), 1, (size_t)n, f) : 0;
	fclose(f);
	return got == out.size();
}

bool ResourceManager::parseMap(int volBits, int offBits) {
	_entries.clear();
	const size_t n = _mapData.size();
	for (size_t p = 0; p + 6 <= n; p += 6) {
		uint16_t id = _mapData[p] | (_mapData[p + 1] << 8);
		uint32_t packed = _mapData[p + 2] | (_mapData[p + 3] << 8) |
		                  (_mapData[p + 4] << 16) | ((uint32_t)_mapData[p + 5] << 24);
		if (id == 0xffff && packed == 0xffffffff) break; // terminator
		ResEntry e;
		e.type = id >> 11;
		e.number = id & 0x7ff;
		e.volume = (uint8_t)(packed >> offBits);
		e.offset = packed & ((1u << offBits) - 1);
		(void)volBits;
		e.owner = this;
		_entries.push_back(e);
	}
	// Validate: every entry's volume exists, its header fits, and its id matches.
	for (auto &e : _entries) {
		auto v = _volumes.find(e.volume);
		if (v == _volumes.end() || e.offset + 8 > _volSizes[e.volume]) return false;
		FILE *f = fopen(v->second.c_str(), "rb");
		if (!f) return false;
		uint8_t h[8];
		fseek(f, (long)e.offset, SEEK_SET);
		bool ok = fread(h, 1, 8, f) == 8;
		fclose(f);
		if (!ok) return false;
		uint16_t hid = h[0] | (h[1] << 8);
		if (hid != (uint16_t)((e.type << 11) | e.number)) return false;
		e.packedSize = h[2] | (h[3] << 8);
		e.unpackedSize = h[4] | (h[5] << 8);
		e.method = h[6] | (h[7] << 8);
	}
	return !_entries.empty();
}

bool ResourceManager::open(const std::string &dir) {
	_dir = dir;
	_entries.clear();
	_volumes.clear();
	_volSizes.clear();
	std::string map = findFile("resource.map");
	if (map.empty() || !readFile(map, _mapData)) {
		_error = "RESOURCE.MAP not found in " + dir;
		return false;
	}
	for (int v = 1; v < 16; v++) {
		char name[32];
		snprintf(name, sizeof(name), "resource.%03d", v);
		std::string p = findFile(name);
		if (p.empty()) continue;
		struct stat st;
		if (stat(p.c_str(), &st) == 0) { _volumes[v] = p; _volSizes[v] = (uint64_t)st.st_size; }
	}
	if (_volumes.empty()) {
		_error = "no RESOURCE.00n volumes found in " + dir;
		return false;
	}
	// The floppy build packs volume:offset as 6:26 bits, the CD build as 4:28.
	// Pick whichever layout validates against the real volume files.
	static const int layouts[][2] = {{6, 26}, {4, 28}};
	for (auto &l : layouts) {
		if (parseMap(l[0], l[1])) {
			_layout = std::to_string(l[0]) + "/" + std::to_string(l[1]);
			return true;
		}
	}
	_error = "RESOURCE.MAP layout not recognised (tried 6/26 and 4/28)";
	return false;
}

static int categoryOf(uint8_t t) {
	switch (t) {
	case (uint8_t)ResType::View: case (uint8_t)ResType::Pic: case (uint8_t)ResType::Palette: case (uint8_t)ResType::Font:
	case (uint8_t)ResType::Cursor: case (uint8_t)ResType::Bitmap: return 1;
	case (uint8_t)ResType::Sound: case (uint8_t)ResType::Patch: return 2;
	case (uint8_t)ResType::Audio: case (uint8_t)ResType::Sync: case (uint8_t)ResType::CdAudio: return 3;
	default: return 0;
	}
}

bool ResourceManager::openSet(const std::string &floppyDir, const std::string &cdDir, const AssetPolicy &policy) {
	_policy = policy;
	_sub[0].reset(); _sub[1].reset();
	const std::string *dirs[2] = {&floppyDir, &cdDir};
	for (int i = 0; i < 2; i++) {
		if (dirs[i]->empty()) continue;
		auto m = std::make_unique<ResourceManager>();
		if (!m->open(*dirs[i])) { _error = m->error(); return false; }
		_sub[i] = std::move(m);
	}
	if (!_sub[0] && !_sub[1]) { _error = "no game folder given"; return false; }
	const ResourceManager *base = _sub[policy.logic] ? _sub[policy.logic].get() : (_sub[0] ? _sub[0].get() : _sub[1].get());
	_entries = base->_entries;
	_dir = _sub[1] ? _sub[1]->_dir : _sub[0]->_dir;
	_layout = base->_layout;
	return true;
}

std::string ResourceManager::dirContaining(const std::string &file) const {
	if (!_sub[0] && !_sub[1]) return findFile(file).empty() ? "" : _dir;
	for (int i : {1, 0}) if (_sub[i] && !_sub[i]->findFile(file).empty()) return _sub[i]->_dir;
	return "";
}

const ResEntry *ResourceManager::find(uint8_t type, uint16_t number) const {
	if (_sub[0] || _sub[1]) {
		int c = categoryOf(type);
		int pref = c == 0 ? _policy.logic : c == 1 ? _policy.graphics : c == 2 ? _policy.sound : _policy.speech;
		for (int i : {pref, 1 - pref}) if (_sub[i]) if (const ResEntry *e = _sub[i]->find(type, number)) return e;
		return nullptr;
	}
	for (auto &e : _entries)
		if (e.type == type && e.number == number) return &e;
	return nullptr;
}

bool ResourceManager::readRaw(const ResEntry &e, std::vector<uint8_t> &out) const {
	if (e.owner && e.owner != this) return e.owner->readRaw(e, out);
	auto v = _volumes.find(e.volume);
	if (v == _volumes.end() || e.packedSize < 4) return false;
	FILE *f = fopen(v->second.c_str(), "rb");
	if (!f) return false;
	fseek(f, (long)e.offset + 8, SEEK_SET);
	out.resize(e.packedSize - 4u);
	size_t got = fread(out.data(), 1, out.size(), f);
	fclose(f);
	return got == out.size();
}

bool ResourceManager::read(const ResEntry &e, std::vector<uint8_t> &out, std::string *err) const {
	if (e.owner && e.owner != this) return e.owner->read(e, out, err);
	std::vector<uint8_t> raw;
	std::string msg;
	bool ok = readRaw(e, raw) && decompress(e.method, raw.data(), raw.size(), e.unpackedSize, out, msg);
	if (!ok && err) *err = msg.empty() ? "read failed" : msg;
	return ok;
}

} // namespace jones
