#include "sound.h"
#include <algorithm>

namespace jones {

static uint16_t u16(const uint8_t *p) { return (uint16_t)(p[0] | (p[1] << 8)); }

bool SoundRes::parse(const std::vector<uint8_t> &d) {
	devices.clear();
	size_t p = 0;
	// Track list: {device id, channel entries of 6 bytes {u16 reserved, u16 offset, u16 size}, 0xFF}*, 0xFF
	while (p < d.size() && d[p] != 0xff) {
		int dev = d[p++];
		std::vector<SoundChannel> &list = devices[dev];
		while (p < d.size() && d[p] != 0xff) {
			if (p + 6 > d.size()) return false;
			size_t off = u16(&d[p + 2]), size = u16(&d[p + 4]);
			p += 6;
			if (off + size > d.size() || size < 2) continue;
			SoundChannel c;
			c.number = d[off] & 15;
			c.hi = d[off] >> 4;
			c.digital = d[off] == 0xfe;
			c.flags = d[off + 1];
			c.data.assign(d.begin() + off + 2, d.begin() + off + size);
			list.push_back(std::move(c));
		}
		p++;   // channel list terminator
	}
	return !devices.empty();
}

SongData buildSong(const std::vector<SoundChannel> &chans) {
	SongData song;
	for (const SoundChannel &c : chans) {
		const std::vector<uint8_t> &d = c.data;
		size_t p = 0;
		uint32_t tick = 0;
		uint8_t status = 0;
		bool done = false;
		while (p < d.size() && !done) {
			// delta time: 0xF8 adds 240 and continues
			while (p < d.size() && d[p] == 0xf8) { tick += 240; p++; }
			if (p >= d.size()) break;
			tick += d[p++];
			if (p >= d.size()) break;
			if (d[p] & 0x80) status = d[p++];
			MidiEvent e;
			e.tick = tick;
			e.status = status;
			if (status == 0xfc) { e.status = 0xfc; song.events.push_back(e); done = true; break; }
			int need = 2;
			if ((status & 0xf0) == 0xc0 || (status & 0xf0) == 0xd0) need = 1;
			else if (status < 0x80 || status >= 0xf0) { done = true; break; }   // unknown: stop this channel
			if (p + need > d.size()) break;
			e.a = d[p++];
			if (need == 2) e.b = d[p++];
			song.events.push_back(e);
		}
		song.endTick = std::max(song.endTick, tick);
	}
	std::stable_sort(song.events.begin(), song.events.end(), [](const MidiEvent &x, const MidiEvent &y) { return x.tick < y.tick; });
	return song;
}

} // namespace jones
