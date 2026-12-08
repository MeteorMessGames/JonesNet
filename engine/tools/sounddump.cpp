// sounddump <dir> [n]: lists the sound resources, their device tracks and control events.
#include "resource.h"
#include "sound.h"
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
using namespace jones;
int main(int argc, char **argv) {
	ResourceManager rm;
	if (argc < 2 || !rm.open(argv[1])) return 1;
	for (auto &e : rm.entries()) {
		if (strcmp(resTypeName(e.type), "sound")) continue;
		if (argc > 2 && e.number != atoi(argv[2])) continue;
		std::vector<uint8_t> d; rm.read(e, d);
		SoundRes r;
		if (!r.parse(d)) { printf("sound %d: parse failed\n", e.number); continue; }
		printf("sound %d (%zu bytes):", e.number, d.size());
		for (auto &kv : r.devices) {
			SongData s = buildSong(kv.second);
			std::map<int, int> ccs; int cc15 = 0;
			for (auto &ev : s.events) {
				if ((ev.status & 0xf0) == 0xb0) ccs[ev.a]++;
				if (ev.channel() == 15) cc15++;
			}
			printf(" [dev %02x: %zuch %zuev end %u s]", kv.first, kv.second.size(), s.events.size(), s.endTick / 60);
			if (argc > 2) { printf("\n   CCs:"); for (auto &c : ccs) printf(" %d:%d", c.first, c.second); printf(" ch15 events %d\n", cc15); }
		}
		printf("\n");
	}
}
