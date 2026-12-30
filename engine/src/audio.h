// Sound system: device registry, music synthesizers and the SCI sequencer. No SDL dependency;
// a host pulls mixed samples with render().
#pragma once
#include "resource.h"
#include "sound.h"
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <chrono>
#include <string>
#include <vector>

namespace jones {

constexpr int kSampleRate = 44100;

// A music synthesizer. Channels are global: sound slot * 16 + MIDI channel.
class Synth {
public:
	virtual ~Synth() {}
	virtual void program(int ch, int prog) = 0;
	virtual void control(int ch, int cc, int val) = 0;
	virtual void noteOn(int ch, int key, int vel) = 0;
	virtual void noteOff(int ch, int key) = 0;
	virtual void pitchBend(int ch, int value14) = 0;
	virtual void silence(int ch) = 0;                   // all notes off immediately
	// The interpreter's channel map, for outputs where the channel number matters (MT-32: channel 9 is the rhythm
	// part): the sound channel ch plays on device channel dev, or nowhere if dev < 0. Not called for other outputs.
	virtual void routeChannel(int /*ch*/, int /*dev*/) {}
	virtual void render(int16_t *stereo, int frames) = 0;   // mixes into the buffer
	virtual void tick() {}                              // the driver's 60 Hz service call, on the sequencer's clock
	// Hardware voices this output shares out per channel with controller 75 (0 = it does not need them).
	virtual int hardwareVoices() const { return 0; }
	// The game's reverb setting (0-10, an entry of the driver's reverb table); only the MT-32 has reverb.
	virtual void reverb(int) {}
	// The module's current reverb (MT-32 only): mode 0-3, time 0-7, level 0-7, Munt's MT-32-compatible model or not.
	virtual bool reverbState(int & /*mode*/, int & /*time*/, int & /*level*/, bool & /*mt32Model*/) { return false; }
	// MT-32 only: whether a patch (prog >= 0) or a rhythm key (prog < 0) has its reverb switch on (-1: unknown).
	virtual int reverbSwitch(int /*prog*/, int /*key*/) { return -1; }
	// The game's master volume (0-15). An output that applies it itself, as mt32.drv does to each channel's volume,
	// returns true and the mixer leaves its music alone; the others are scaled in the mix.
	virtual bool masterVolume(int) { return false; }
};

enum class DeviceKind { Music, Speech };

// One user-selectable output type.
struct DeviceDesc {
	std::string key;        // stable id used in config files
	std::string name;       // shown in menus
	DeviceKind kind;
	int trackDevice;        // device id of the sound-resource track this output consumes (-1 = none)
	bool needsSoundfont;
	std::string note;       // short description
};

struct PatchBank;

// A stand-in for one of the MT-32's PCM waves, for Munt without ROM files (mt32_synth.h): samples mono at 32 kHz,
// -1..1; pitch: the wave table's pitch value (4096 per octave, 20480 = the wave's own speed at key 60).
struct Mt32Wave { int number; std::vector<float> samples; bool loop; int pitch; };
// How to make one from a soundfont: the sample the soundfont plays for key/bank/preset, cut and tuned to the
// MT-32 wave's measured length, loop, loudness and pitch (f60: Hz at key 60, 0 = unpitched: speedPitch as is).
// A timbre of our own in place of built-in timbre `index` (0-63 group A, 64-127 group B, 128-157 rhythm R01-R30): 246 bytes, the MT-32's
// timbre layout (14 common bytes, four 58-byte partials).
struct Mt32Timbre { int index; std::vector<uint8_t> data; };
struct Mt32WaveSpec { int wave, bank, preset, key; bool loop; int length; float rms, f60; int speedPitch; };

class SoundSystem {
public:
	explicit SoundSystem(const ResourceManager &rm);
	~SoundSystem();

	// --- registry ---
	const std::vector<DeviceDesc> &devices() const { return _devices; }
	// Selects a music device; falls back to the nearest implemented one. Returns the key actually used.
	std::string selectMusic(const std::string &key);
	const std::string &musicKey() const { return _musicKey; }
	const ResourceManager &resources() const { return _rm; }
	// Voices the original driver for the current music output reports (its function 0, CL): the game pauses the
	// music under speech on a 1-voice device and swaps in simpler songs at start on 3 voices or fewer.
	int polyphony() const;
	bool implemented(const std::string &key) const;
	// Where the soundfont for GM / MT-32 emulation was found ("" if none).
	void setSoundfont(const std::string &path) { _sfPath = path; }
	std::string findSoundfont() const;
	const std::string &soundfontInUse() const { return _sfPath; }
	// MT-32 control ROM the emulation uses ("" = none found; the MT-32 choice then uses the soundfont).
	const std::string &mt32RomInUse() const { return _mt32Roms; }
	std::vector<std::string> mt32RomDirs() const;

	// --- playback (called from the VM thread) ---
	int init(int soundNumber, bool effect = false);   // returns a handle (> 0) or 0; effect = a sound effect rather than music
	void dispose(int handle);
	// priority: the Sound object's priority (the play list runs highest first); bed: started with playBed (every
	// channel keeps its own number on the device).
	void play(int handle, int loop, int volume, int priority = 0, bool bed = false);
	void setPriority(int handle, int priority);
	void stop(int handle);
	// counted: as the CD interpreter, each pause adds one and each resume takes one away (never below none); the
	// sound plays again only when none are left. Otherwise (older replay rules, floppy) pause is on or off.
	void pause(int handle, bool on, bool counted = false);
	void setVolume(int handle, int vol);
	void setLoop(int handle, int loop);
	void fade(int handle, int target, int ticksPerStep, int step, bool stopAfter);
	void sendMidi(int handle, int channel, int status, int a, int b);
	bool signalOf(int handle, int &signal, int &dataInc, int &min, int &sec, int &frame);   // consumes the signal
	bool isPlaying(int handle);
	void masterVolume(int v);
	int masterVolume() const { return _master; }
	// Global reverb (DoSound 19). Every song in the game asks for this one; the interpreter starts at 0.
	int reverb() const { return _reverb; }
	int reverb(int v);   // sets it (0-10; others ignored) and returns the previous setting
	void stopAll();
	// Game-clock mode: the sequencers, cues and speech position advance only when the game's virtual clock does
	// (advanceTo), never with the audio device's own timing, so the same inputs always give the game the same
	// sound signals. The audio thread then only renders what the sequencers have already sent to the synth.
	void setExternalClock(bool on);
	bool speechActive() { std::lock_guard<std::mutex> lk(_mu); return _speechVmOn && !_speechHeld && !_speechPaused; }   // a spoken line playing now (game clock; not one only loaded ahead)
	void resetClock() { std::lock_guard<std::mutex> lk(_mu); _vmTick = 0; _speechVmOn = false; }
	// A fresh game (new or restored): forget every sound the previous one had, so stale handles and elapsed times can't leak in.
	void reset();
	void advanceTo(uint32_t tick);
	// Player volume levels, 0..100 percent, applied on top of what the game asks for.
	void musicGain(int pct) { _musicGain = pct < 0 ? 0 : pct > 100 ? 100 : pct; refreshVolumes(); }
	void sfxGain(int pct) { _sfxGain = pct < 0 ? 0 : pct > 100 ? 100 : pct; refreshVolumes(); }
	void speechGain(int pct) { _speechGain = pct < 0 ? 0 : pct > 100 ? 100 : pct; }
	int musicGain() const { return _musicGain; }
	int sfxGain() const { return _sfxGain; }
	int speechGain() const { return _speechGain; }

	// --- digital speech (audio001.002) ---
	// Returns the clip length in 60 Hz ticks, or 0 if the clip does not exist.
	int speechPlay(int number);
	// DoAudio 1 and 2 as audblast.drv: preload loads a clip and holds it at position 0 (fn4); play starts the preloaded
	// clip without loading it again, or loads and starts another one (fn5).
	int speechPreload(int number);
	int speechStart(int number);
	void speechStop();
	void speechPause(bool on);
	int speechPosition();                // ticks since start, -1 when not playing
	void speechRate(int hz) { _speechRate = hz; }
	// The clip being spoken now (its audio number), or -1.
	int speechNumber() { return speechPosition() >= 0 ? _speechNum : -1; }
	bool silentLines = true;   // floppy speech data: lines take their spoken time in silence (off in online games, which keep 0.7.1's timing)
	// Online games: every line lasts its CD length (cdaudio.map), whatever the speech output, speech data or disc image,
	// because the game waits on it and every client must wait alike. The sound itself plays as the output can.
	bool cdLineLengths = false;
	int talkerClip = -1;   // the last clip lip-synced to a talker (DoSync start): the floppy printed those lines with the bubble's tail at the talker
	void speechVolume(int v) { _speechVol = v < 0 ? 0 : v > 127 ? 127 : v; }
	// Speech output type: "dac-sb", "dac-tandy", "dac-ps1", "dac-disney"
	std::string selectSpeech(const std::string &key);
	const std::string &speechKey() const { return _speechKey; }
	bool speechImplemented(const std::string &key) const;
	// Red-book track: found from a .cue/.bin image (JONES_CDCUE, next to the game files, or one level up).
	bool cdAudioAvailable();

	// Host screens (settings, chat) stop the game's clock, which would leave the synth holding its last notes: while
	// paused (counted, so screens can nest) the output fades out in a few milliseconds and then stays silent without
	// the synth or speech moving on; on resume it fades back in where it stopped. Audio only: the game never sees it.
	void hostPause(bool on);

	// Online: while the game's own goal or statistics screen is looked at during another player's turn (then put back
	// as it was), nothing the game does reaches the sounds or speech: `frozen`. Clicks on host buttons, and the game's
	// button click in that look, come from `click`: sound 23 recorded once at start and mixed in on its own.
	bool frozen = false;
	void setClick(std::vector<int16_t> stereo) { std::lock_guard<std::mutex> lk(_mu); _click = std::move(stereo); _clickPos = _click.size(); }
	void playClick() { std::lock_guard<std::mutex> lk(_mu); _clickPos = 0; }
	bool hasClick() { std::lock_guard<std::mutex> lk(_mu); return !_click.empty(); }

	// --- tools (timbrematch) ---
	// GM output: play MT-32 patch `patch` as GM program prog (-1: the built-in choice), shifted `shift` keys, at `gain`.
	void setGmTune(int patch, int prog, int shift, float gain);
	std::string patchInfo(int patch) const;
	std::unique_ptr<Synth> makeOutput(const std::string &key) { return makeSynth(key); }
	bool soundfontWave(const Mt32WaveSpec &spec, Mt32Wave &out);
	std::vector<Mt32Wave> standInWaves();   // all of kMt32StandIns the soundfont can make           // false: no such sample / no soundfont
	std::unique_ptr<Synth> makeNoRomMt32(const std::vector<Mt32Wave> &waves, const std::vector<Mt32Timbre> &timbres = {});   // Munt without ROMs

	// --- host side (audio thread or offline renderer) ---
	void render(int16_t *stereo, int frames);

private:
	void renderNow(int16_t *stereo, int frames);
	static constexpr int kPauseFade = 882;   // 20 ms at 44.1 kHz
	static constexpr int kStallMs = 300;     // the game clock still this long: the music is held (see _stalled)
	int _hostPause = 0, _fadeOut = 0, _fadeIn = 0;
	std::vector<int16_t> _click;
	size_t _clickPos = 0;
	void mixClick(int16_t *stereo, int frames);
	// The music is timed by the game's clock. When that clock stops (online: the turn being sent, the other player's
	// next moves not here yet) the notes already sounding would hang on: the music is paused instead (faded out, its
	// timeline held) until the clock moves again. Speech goes on.
	std::chrono::steady_clock::time_point _lastAdvance{};
	int _stallFadeOut = 0, _stallFadeIn = 0;
	bool _stalled = false;
	struct Playing;
	void advance(Playing &p);
	int effVol(const Playing &p) const;
	void refreshVolumes();
	void sendVolumes();   // under the lock
	bool _volumesDirty = false;   // a volume changed while host-paused: sent on resume
	int _musicGain = 100, _sfxGain = 100, _speechGain = 100;
	void dispatch(Playing &p, const MidiEvent &e);
	void buildSongFor(Playing &p);
	void assignVoices();
	// The interpreter's channel mapping (scidhv 2097:0a15): every playing sound shares one set of 16 device channels
	// and the driver's voices. Every output but GM (no driver in the original); the MT-32 only with its ROMs, and there
	// the device channel numbers matter too: a moved channel-9 part plays on a melodic part with the game's own timbres.
	bool usesChannelMap() const;
	void mapChannels();
	void tickAll();
	std::map<int, int> _voicesSent;   // synth channel -> voices last given with controller 75
	uint32_t _prevOwner[16] = {0};    // the last channel map: device channel -> sound (its play serial) and channel
	int _prevChannel[16] = {-1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1};
	bool _voicesDirty = false;
	uint32_t _playSerial = 0;
	std::shared_ptr<SoundRes> load(int number);
	std::unique_ptr<Synth> makeSynth(const std::string &key);

	const ResourceManager &_rm;
	std::vector<DeviceDesc> _devices;
	std::string _musicKey, _sfPath;
	bool _synthMaster = false;
	std::vector<int16_t> _speechBuf;   // the current synth applies the master volume itself
	std::unique_ptr<Synth> _synth;
	std::shared_ptr<PatchBank> _bank;
	void *_sfBase = nullptr;      // shared soundfont (tsf*)
	std::string _sfBasePath;
	std::map<int, std::shared_ptr<SoundRes>> _cache;
	std::vector<std::unique_ptr<Playing>> _sounds;   // index + 1 = handle
	std::mutex _mu;
	int _master = 12;
	std::string _mt32Roms;
	int _reverb = 0;
	// speech state
	struct SpeechMap { uint32_t offset, size; };
	std::map<int, SpeechMap> _speechMap;
	bool _speechMapLoaded = false;
	std::vector<uint8_t> _speech;        // current clip, unsigned 8-bit
	std::vector<int16_t> _cdClip;        // current red-book clip, stereo 44.1 kHz
	bool _cdMode = false;
	std::string _cdBin; uint64_t _cdStart = 0; bool _cdProbed = false;
	std::map<int, SpeechMap> _cdMap;
	bool _cdMapLoaded = false;
	void loadCdMap();
	int speechPlayOutput(int number);         // speechPlay as the speech output has it
	size_t _speechPos = 0;               // in source samples
	double _speechFrac = 0;
	bool _speechOn = false, _speechPaused = false;
	bool _speechHeld = false;                 // preloaded, not started: silent, position 0
	int _speechRate = 11025, _speechVol = 127;
	int _speechNum = -1;                      // number of the clip last started (for captions)
	std::string _speechKey = "dac-sb";
	int _dacRate = 11025, _dacBits = 8;  // emulated output chip
	int _tickFrac = 0;
	bool _external = false;
	class TimedSynth *_timed = nullptr;   // _synth, which stamps each message with its tick (see audio.cpp)
	uint32_t _vmTick = 0;                     // game-clock ticks the sequencers have been advanced to
	bool _speechVmOn = false;                 // speech as the game sees it (game-clock position)
	int _speechVmPos = 0, _speechVmLen = 0;
};

// Downloads the MIT-licensed FluidR3_GM soundfont (about 148 MB) to dest using the system curl.
bool downloadSoundfont(const std::string &dest);

} // namespace jones
