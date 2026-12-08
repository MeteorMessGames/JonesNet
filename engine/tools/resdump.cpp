// resdump <game dir>: lists resources and compression methods in a Jones install.
#include "resource.h"
#include <cstdio>
#include <map>

int main(int argc, char **argv) {
	if (argc < 2) { fprintf(stderr, "usage: %s <game dir>\n", argv[0]); return 2; }
	jones::ResourceManager rm;
	if (!rm.open(argv[1])) { fprintf(stderr, "error: %s\n", rm.error().c_str()); return 1; }
	std::map<int, int> byType;
	std::map<int, int> byMethod;
	for (auto &e : rm.entries()) { byType[e.type]++; byMethod[e.method]++; }
	printf("layout %s, %zu resources\n", rm.layout().c_str(), rm.entries().size());
	for (auto &t : byType) printf("  %-8s %d\n", jones::resTypeName((uint8_t)t.first), t.second);
	printf("compression methods:");
	for (auto &m : byMethod) printf("  %d=%d", m.first, m.second);
	printf("\n");
	if (argc > 2) for (auto &e : rm.entries())
		printf("%-8s %4u vol%u @%u packed=%u unpacked=%u method=%u\n", jones::resTypeName(e.type),
		       e.number, e.volume, e.offset, e.packedSize, e.unpackedSize, e.method);
	return 0;
}
