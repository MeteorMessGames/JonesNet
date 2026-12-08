// SCI1 script resource parser (clean-room). A script is a sequence of blocks:
//   u16 type, u16 size (size includes this 4-byte header); type 0 ends the list.
#pragma once
#include <cstdint>
#include <string>
#include <vector>

namespace jones {

enum BlockType : uint16_t {
	kBlkEnd = 0, kBlkObject = 1, kBlkCode = 2, kBlkSynonyms = 3, kBlkSaids = 4, kBlkStrings = 5,
	kBlkClass = 6, kBlkExports = 7, kBlkRelocs = 8, kBlkPreload = 9, kBlkLocals = 10
};

struct Method { uint16_t selector; uint16_t codeOffset; };

struct ScriptObject {
	bool isClass = false;
	uint32_t blockPos = 0;             // start of the block (its 4-byte header)
	uint16_t localsOffset = 0;
	uint16_t propCount = 0;
	std::vector<uint16_t> propValues;  // species, superClass, -info-, name, ...
	std::vector<uint16_t> propSelectors; // classes only: selector id of each property
	std::vector<Method> methods;
};

struct Block { uint16_t type; uint32_t pos; uint32_t size; };

struct Script {
	uint16_t number = 0;
	std::vector<uint8_t> data;
	std::vector<Block> blocks;
	std::vector<uint16_t> exports;     // code offsets within the script
	int exportStride = 0;              // bytes per export entry in the file: 4 on the CD build, 2 on the floppy build
	std::vector<ScriptObject> objects; // objects and classes, in file order
	std::vector<uint16_t> locals;      // initial local variable values
	std::vector<uint16_t> relocs;      // offsets of words holding script-relative pointers
	std::string error;                 // empty when the script parsed cleanly
};

bool parseScript(uint16_t number, const std::vector<uint8_t> &data, Script &out);

} // namespace jones
