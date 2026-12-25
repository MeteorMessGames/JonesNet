// Sound resources (SCI1) and the music sequencer.
#pragma once
#include <cstdint>
#include <map>
#include <string>
#include <vector>

namespace jones {

// One MIDI-like channel track inside a sound resource.
struct SoundChannel {
	int number = 0;          // MIDI channel 0-15 (15 carries SCI control events)
	int flags = 0;           // header byte 2: voices (low nibble) and priority (high nibble, 0 = essential)
	int hi = 0;              // header byte 1's high nibble: 1 = don't map, 2 = don't remap, 4 = muted
	bool digital = false;    // a digital (0xFE) track entry
	std::vector<uint8_t> data;   // events, starting after the 2-byte channel header
};

// A sound resource: for each device id, the channel tracks to play on that kind of hardware.
struct SoundRes {
	std::map<int, std::vector<SoundChannel>> devices;
	bool parse(const std::vector<uint8_t> &d);
};

struct MidiEvent {
	uint32_t tick = 0;       // absolute, 60 ticks per second
	uint8_t status = 0;      // 0x80-0xEF channel messages; 0xFC end; 0xFF marker for loop point
	uint8_t a = 0, b = 0;
	uint8_t channel() const { return status & 15; }
};

// Merges the channels of one device track list into a single time-ordered event list.
struct SongData {
	std::vector<MidiEvent> events;
	uint32_t endTick = 0;
	int64_t loopTick = -1;    // loop-point marker tick, if the data has one
};
SongData buildSong(const std::vector<SoundChannel> &chans);

} // namespace jones
