// SCI resource decompressors (clean-room). Method numbers are as stored in the volume header.
//   0 = stored, 1 = Huffman with an embedded tree (MSB-first), 2 = LZW (9-12 bit, MSB-first,
//   code width grows one entry early). SCI0 volumes used 1/2 the other way round.
#pragma once
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace jones {

// Decodes `n` bytes at `src` into exactly `outSize` bytes. Returns false and fills `err` on failure.
bool decompress(uint16_t method, const uint8_t *src, size_t n, size_t outSize,
                std::vector<uint8_t> &out, std::string &err);

bool lzwDecode(const uint8_t *src, size_t n, size_t outSize, std::vector<uint8_t> &out,
               std::string &err, bool earlyChange);
bool huffmanDecode(const uint8_t *src, size_t n, size_t outSize, std::vector<uint8_t> &out,
                   std::string &err);

} // namespace jones
