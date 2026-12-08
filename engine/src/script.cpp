#include "script.h"

namespace jones {

static uint16_t rd16(const std::vector<uint8_t> &d, size_t p) { return (uint16_t)(d[p] | (d[p + 1] << 8)); }

bool parseScript(uint16_t number, const std::vector<uint8_t> &d, Script &s) {
	s = Script();
	s.number = number;
	s.data = d;
	auto fail = [&](const std::string &m) { s.error = "script " + std::to_string(number) + ": " + m; return false; };

	size_t pos = 0;
	for (;;) {
		if (pos + 2 > d.size()) return fail("ran off the end without an end block");
		uint16_t type = rd16(d, pos);
		if (type == kBlkEnd) break;
		if (pos + 4 > d.size()) return fail("truncated block header");
		uint16_t size = rd16(d, pos + 2);
		if (size < 4 || pos + size > d.size()) return fail("block at " + std::to_string(pos) + " has bad size " + std::to_string(size));
		s.blocks.push_back({type, (uint32_t)pos, size});
		const size_t body = pos + 4, bodyLen = size - 4;

		switch (type) {
		case kBlkExports: {
			if (bodyLen < 2) return fail("short exports block");
			uint16_t n = rd16(d, body);
			// Entry size is inferred from the block size: 4 bytes (offset + zero word) or 2 bytes (offset only).
			int stride = 0;
			if (bodyLen == 2u + 4u * n) stride = 4;
			else if (bodyLen == 2u + 2u * n) stride = 2;
			else return fail("exports block size does not match its count");
			s.exportStride = stride;
			for (uint16_t i = 0; i < n; i++) s.exports.push_back(rd16(d, body + 2 + stride * i));
			break;
		}
		case kBlkObject:
		case kBlkClass: {
			if (bodyLen < 10) return fail("short object block");
			if (rd16(d, body) != 0x1234) return fail("object block without 0x1234 marker at " + std::to_string(pos));
			ScriptObject o;
			o.isClass = type == kBlkClass;
			o.blockPos = (uint32_t)pos;
			o.localsOffset = rd16(d, body + 2);
			uint16_t fnTable = rd16(d, body + 4);
			o.propCount = rd16(d, body + 6);
			size_t p = body + 8;
			size_t need = 8 + 2u * o.propCount * (o.isClass ? 2 : 1);
			if (bodyLen < need) return fail("object properties overrun block");
			for (uint16_t i = 0; i < o.propCount; i++, p += 2) o.propValues.push_back(rd16(d, p));
			if (o.isClass) for (uint16_t i = 0; i < o.propCount; i++, p += 2) o.propSelectors.push_back(rd16(d, p));
			// The method table's offset is stored relative to the property-count word.
			size_t mt = body + 6 + fnTable;
			if (mt != p) return fail("method table not where expected in object at " + std::to_string(pos));
			if (mt + 2 > pos + size) return fail("method table overruns block");
			uint16_t m = rd16(d, mt);
			if (bodyLen != need + 2 + 2u * m + 2 + 2u * m) return fail("object block size does not match its method count at " + std::to_string(pos));
			for (uint16_t i = 0; i < m; i++) {
				uint16_t sel = rd16(d, mt + 2 + 2 * i);
				uint16_t off = rd16(d, mt + 2 + 2 * m + 2 + 2 * i); // after a zero separator word
				o.methods.push_back({sel, off});
			}
			s.objects.push_back(std::move(o));
			break;
		}
		case kBlkLocals:
			for (size_t i = 0; i + 1 < bodyLen; i += 2) s.locals.push_back(rd16(d, body + i));
			break;
		case kBlkRelocs: {
			if (bodyLen < 2) return fail("short relocation block");
			uint16_t n = rd16(d, body);
			// Either n offsets, or a leading zero entry plus n offsets (CD build).
			size_t entries;
			if (bodyLen == 2u + 2u * (n + 1u)) entries = n + 1u;
			else if (bodyLen == 2u + 2u * n) entries = n;
			else return fail("relocation block size does not match its count");
			for (size_t i = 0; i < entries; i++) s.relocs.push_back(rd16(d, body + 2 + 2 * i));
			break;
		}
		default: break; // code, strings, synonyms, saids, preload: kept as raw blocks
		}
		pos += size;
	}
	for (uint16_t e : s.exports)
		if (e >= d.size()) return fail("export offset beyond script");
	for (auto &o : s.objects)
		for (auto &m : o.methods)
			if (m.codeOffset >= d.size()) return fail("method code offset beyond script");
	for (uint16_t r : s.relocs)
		if (r + 1u >= d.size()) return fail("relocation offset beyond script");
	return true;
}

} // namespace jones
