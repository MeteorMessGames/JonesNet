// scriptcheck <game dir>: parses every script and checks structure against the vocabularies.
#include "resource.h"
#include "script.h"
#include "vocab.h"
#include <cstdio>
#include <cstring>

int main(int argc, char **argv) {
	if (argc < 2) { fprintf(stderr, "usage: %s <dir>\n", argv[0]); return 2; }
	jones::ResourceManager rm;
	if (!rm.open(argv[1])) { fprintf(stderr, "%s\n", rm.error().c_str()); return 1; }
	auto load = [&](const char *type, int num, std::vector<uint8_t> &d) {
		for (auto &e : rm.entries())
			if (!strcmp(jones::resTypeName(e.type), type) && e.number == num) return rm.read(e, d);
		return false;
	};
	std::vector<uint8_t> v;
	std::vector<std::string> sel, kern;
	if (!load("vocab", 997, v) || !jones::parseSelectorNames(v, sel)) { fprintf(stderr, "no selector vocab\n"); return 1; }
	if (!load("vocab", 999, v) || !jones::parseKernelNames(v, kern)) { fprintf(stderr, "no kernel vocab\n"); return 1; }
	printf("%zu selectors, %zu kernel names\n", sel.size(), kern.size());

	int scripts = 0, bad = 0, objs = 0, classes = 0, methods = 0, exportsN = 0, badSel = 0;
	for (auto &e : rm.entries()) {
		if (strcmp(jones::resTypeName(e.type), "script")) continue;
		std::vector<uint8_t> d;
		jones::Script s;
		if (!rm.read(e, d) || !jones::parseScript(e.number, d, s)) {
			bad++;
			printf("FAIL %s\n", s.error.empty() ? "read/decode error" : s.error.c_str());
			continue;
		}
		scripts++;
		exportsN += (int)s.exports.size();
		for (auto &o : s.objects) {
			(o.isClass ? classes : objs)++;
			methods += (int)o.methods.size();
			for (auto id : o.propSelectors) if (id >= sel.size()) badSel++;
			for (auto &m : o.methods) if (m.selector >= sel.size()) badSel++;
		}
	}
	printf("%d scripts OK, %d failed; %d objects, %d classes, %d methods, %d exports; %d selector ids out of range\n",
	       scripts, bad, objs, classes, methods, exportsN, badSel);
	// Show the root class so a human can eyeball it.
	for (auto &e : rm.entries()) {
		if (strcmp(jones::resTypeName(e.type), "script") || e.number != 999) continue;
		std::vector<uint8_t> d; jones::Script s;
		rm.read(e, d); jones::parseScript(999, d, s);
		for (auto &o : s.objects) if (o.isClass) {
			printf("script 999 first class: props:");
			for (auto id : o.propSelectors) printf(" %s", sel[id].c_str());
			printf(" | methods:");
			for (auto &m : o.methods) printf(" %s@%u", sel[m.selector].c_str(), m.codeOffset);
			printf("\n");
			break;
		}
	}
	return bad || badSel ? 1 : 0;
}
