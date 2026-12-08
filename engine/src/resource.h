// Clean-room SCI resource loader for Jones in the Fast Lane (floppy + CD).
// Reads RESOURCE.MAP and RESOURCE.00n from a game directory (case-insensitive).
#pragma once
#include <cstdint>
#include <string>
#include <vector>
#include <map>
#include <memory>

namespace jones {

enum class ResType : uint8_t {
	View = 0, Pic, Script, Text, Sound, Memory, Vocab, Font, Cursor, Patch,
	Bitmap, Palette, CdAudio, Audio, Sync, Message, Map, Heap
};
const char *resTypeName(uint8_t t);

struct ResEntry {
	uint8_t type = 0;
	uint16_t number = 0;
	uint8_t volume = 0;
	const class ResourceManager *owner = nullptr;   // which opened game directory holds this entry
	uint32_t offset = 0;
	// filled when the volume header is read
	uint16_t packedSize = 0, unpackedSize = 0, method = 0;
};

// Which data sets a game folder can supply independently of the others.
struct AssetPolicy {
	// 0 = floppy build, 1 = CD build, per category
	int logic = 1;       // scripts, vocabularies, text, messages
	int graphics = 1;    // views, pictures, palettes, fonts, cursors
	int sound = 1;       // music resources and instrument patches
	int speech = 1;      // digital speech and lip-sync cues
	void setAll(int v) { logic = graphics = sound = speech = v; }
};

class ResourceManager {
public:
	// Opens a floppy folder and/or a CD folder and routes each resource category to the chosen one,
	// falling back to the other build when the chosen one lacks the resource.
	bool openSet(const std::string &floppyDir, const std::string &cdDir, const AssetPolicy &policy);
	bool hasSet(int which) const { return which >= 0 && which < 2 && _sub[which]; }
	const AssetPolicy &policy() const { return _policy; }
	// Directory (of any opened set) containing the named file, "" if none; speech preferred from the CD set.
	std::string dirContaining(const std::string &file) const;

	// Returns false and sets error() if the directory is not a usable game.
	bool open(const std::string &dir);
	const std::string &error() const { return _error; }
	const std::string &dir() const { return _dir; }
	const std::vector<ResEntry> &entries() const { return _entries; }
	// Which map layout was detected, e.g. "6/26" (volume/offset bits)
	const std::string &layout() const { return _layout; }
	// First entry for a type/number, or nullptr. (The floppy map lists some resources once per disk.)
	const ResEntry *find(uint8_t type, uint16_t number) const;
	// Reads the raw (still compressed) payload of an entry.
	bool readRaw(const ResEntry &e, std::vector<uint8_t> &out) const;
	// Reads and decompresses an entry; on failure returns false and sets lastError().
	bool read(const ResEntry &e, std::vector<uint8_t> &out, std::string *err = nullptr) const;

private:
	std::string findFile(const std::string &name) const;
	bool parseMap(int volBits, int offBits);
	std::string _dir, _error, _layout;
	std::unique_ptr<ResourceManager> _sub[2];   // floppy, CD (composite mode)
	AssetPolicy _policy;
	std::vector<ResEntry> _entries;
	std::map<int, std::string> _volumes;
	std::map<int, uint64_t> _volSizes;
	std::vector<uint8_t> _mapData;
};

} // namespace jones
