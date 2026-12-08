// resverify <game dir> [<other game dir>]
// Decodes every resource and checks the size. With a second directory, also reports how many
// resources are byte-identical to the same type/number in the other install.
#include "decompress.h"
#include "resource.h"
#include <cstdio>
#include <cstring>
#include <map>

int main(int argc, char **argv) {
	if (argc < 2) { fprintf(stderr, "usage: %s <dir> [<other dir>]\n", argv[0]); return 2; }
	jones::ResourceManager rm, other;
	if (!rm.open(argv[1])) { fprintf(stderr, "%s: %s\n", argv[1], rm.error().c_str()); return 1; }
	bool haveOther = argc > 2 && other.open(argv[2]);
	std::map<int, int> okBy, badBy;
	std::map<std::string, int> errs;
	std::map<int, std::vector<uint8_t>> seen; // type<<16|number -> data, to compare duplicate entries
	int dups = 0, dupsDiffer = 0;
	int same = 0, differ = 0, onlyHere = 0;
	struct Cnt { int same = 0, differ = 0, here = 0, there = 0; };
	std::map<int, Cnt> perType;
	for (auto &e : rm.entries()) {
		std::vector<uint8_t> data;
		std::string err;
		if (!rm.read(e, data, &err)) { badBy[e.method]++; errs[err]++; continue; }
		okBy[e.method]++;
		int key = (e.type << 16) | e.number;
		auto it = seen.find(key);
		if (it == seen.end()) seen[key] = data;
		else { dups++; if (it->second != data) dupsDiffer++; }
		if (!haveOther) continue;
		const jones::ResEntry *o = nullptr;
		for (auto &x : other.entries()) if (x.type == e.type && x.number == e.number) { o = &x; break; }
		if (!o) { onlyHere++; perType[e.type].here++; continue; }
		std::vector<uint8_t> od;
		if (other.read(*o, od) && od == data) { same++; perType[e.type].same++; }
		else { differ++; perType[e.type].differ++; }
	}
	int bad = 0;
	for (auto &m : okBy) printf("method %d: %d decoded OK\n", m.first, m.second);
	for (auto &m : badBy) { printf("method %d: %d FAILED\n", m.first, m.second); bad += m.second; }
	for (auto &e : errs) printf("  %4d x %s\n", e.second, e.first.c_str());
	printf("duplicate map entries: %d, of which %d differ in content\n", dups, dupsDiffer);
	if (haveOther) {
		for (auto &o : other.entries()) {
			bool found = false;
			for (auto &x : rm.entries()) if (x.type == o.type && x.number == o.number) { found = true; break; }
			if (!found) perType[o.type].there++;
		}
		printf("vs other install: %d identical, %d differ, %d only in this one\n", same, differ, onlyHere);
		printf("  %-8s %9s %7s %9s %10s\n", "type", "identical", "differ", "only here", "only other");
		for (auto &t : perType)
			printf("  %-8s %9d %7d %9d %10d\n", jones::resTypeName((uint8_t)t.first), t.second.same, t.second.differ, t.second.here, t.second.there);
	}
	return bad ? 1 : 0;
}
