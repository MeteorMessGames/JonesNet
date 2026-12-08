// gfxdump <dir> pic|view <n> <out.ppm> [loop cel]  -- renders a picture or one view cel to a PPM.
#include "gfx.h"
#include "resource.h"
#include <cstdio>
#include <cstdlib>
#include <cstring>

using namespace jones;

int main(int argc, char **argv) {
	if (argc < 5) { fprintf(stderr, "usage: %s <dir> pic|view <n> <out.ppm> [loop cel]\n", argv[0]); return 2; }
	ResourceManager rm;
	if (!rm.open(argv[1])) { fprintf(stderr, "%s\n", rm.error().c_str()); return 1; }
	bool isPic = !strcmp(argv[2], "pic");
	int num = atoi(argv[3]);
	const ResEntry *e = nullptr;
	for (auto &x : rm.entries()) if (!strcmp(resTypeName(x.type), argv[2]) && x.number == num) { e = &x; break; }
	if (!e) { fprintf(stderr, "not found\n"); return 1; }
	std::vector<uint8_t> d; std::string err;
	if (!rm.read(*e, d, &err)) { fprintf(stderr, "%s\n", err.c_str()); return 1; }
	Palette pal;
	for (int i = 0; i < 256; i++) pal.r[i] = pal.g[i] = pal.b[i] = i;
	std::vector<uint8_t> img; int w, h;
	if (isPic) {
		Picture p;
		bool ok = drawPicture(d, p, &err);
		printf("ops: %s\n%s\n", p.log.c_str(), ok ? "ok" : err.c_str());
		if (p.hasPalette) pal = p.palette;
		img = p.visual; w = kScreenW; h = kScreenH;
	} else {
		View v;
		if (!parseView(d, v, &err)) { fprintf(stderr, "%s\n", err.c_str()); return 1; }
		int lp = argc > 5 ? atoi(argv[5]) : 0, cl = argc > 6 ? atoi(argv[6]) : 0;
		printf("loops %zu palette %d\n", v.loops.size(), (int)v.hasPalette);
		for (size_t i = 0; i < v.loops.size(); i++) printf(" loop %zu: %zu cels (alt %d mirror %d)\n", i, v.loops[i].cels.size(), v.loops[i].altLoop, v.loops[i].mirror);
		if (v.hasPalette) pal = v.palette;
		if (lp >= (int)v.loops.size() || cl >= (int)v.loops[lp].cels.size()) { fprintf(stderr, "no such cel\n"); return 1; }
		Cel &c = v.loops[lp].cels[cl];
		printf("cel %dx%d disp %d,%d clear %d\n", c.w, c.h, c.dx, c.dy, c.clear);
		img = c.px; w = c.w; h = c.h;
	}
	FILE *f = fopen(argv[4], "wb");
	fprintf(f, "P6\n%d %d\n255\n", w, h);
	for (uint8_t px : img) { uint8_t rgb[3] = {pal.r[px], pal.g[px], pal.b[px]}; fwrite(rgb, 1, 3, f); }
	fclose(f);
	return 0;
}
