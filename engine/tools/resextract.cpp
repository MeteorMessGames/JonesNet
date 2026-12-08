// resextract <game dir> <type name> <number> <out file>   (decompressed payload)
#include "resource.h"
#include <cstdio>
#include <cstdlib>
#include <cstring>

int main(int argc, char **argv) {
	if (argc < 5) { fprintf(stderr, "usage: %s <dir> <type> <number> <out>\n", argv[0]); return 2; }
	jones::ResourceManager rm;
	if (!rm.open(argv[1])) { fprintf(stderr, "%s\n", rm.error().c_str()); return 1; }
	int num = atoi(argv[3]);
	for (auto &e : rm.entries()) {
		if (strcmp(jones::resTypeName(e.type), argv[2]) != 0 || e.number != num) continue;
		std::vector<uint8_t> d; std::string err;
		if (!rm.read(e, d, &err)) { fprintf(stderr, "decode failed: %s\n", err.c_str()); return 1; }
		FILE *f = fopen(argv[4], "wb");
		if (!f) { perror("open"); return 1; }
		fwrite(d.data(), 1, d.size(), f);
		fclose(f);
		return 0;
	}
	fprintf(stderr, "not found\n");
	return 1;
}
