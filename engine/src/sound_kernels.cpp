// DoSound / DoAudio kernels on top of SoundSystem.
#include "audio.h"
#include "kernels.h"
#include <memory>

namespace jones {

void registerSoundKernels(Vm &vm, SoundSystem &snd) {
	SoundSystem *S = &snd;
	auto prop = [](Vm &v, Value o, const char *n) { return v.send(o, n).s(); };
	auto setp = [](Vm &v, Value o, const char *n, int x) { v.send(o, n, {I(x)}); };

	// The floppy release's interpreter (SCIV256.EXE, DoSound at 1d35:022f) has the older 15-entry table; its scripts
	// (6/26 resource map) number the calls by it. Mapped onto the CD numbers used below: 0 volume, 1 sound on,
	// 2 restore, 3 voices, 4 update, 5 init, 6 dispose, 7 play (obj, bed), 8 stop, 9 pause, 10 fade, 11 cues,
	// 12 send MIDI, 13 reverb, 14 hold.
	static const int kFloppyOps[15] = {0, 1, 2, 3, 20, 6, 7, 8, 9, 10, 11, 17, 18, 19, 12};
	const bool floppyOps = vm.resources().layout() == "6/26";

	auto cdStop = [floppyOps](Vm &v) { return !floppyOps && v.compatRev >= 6; };   // replay rules 6: the CD interpreter's stop and pause
	vm.setKernel("DoSound", [S, prop, setp, floppyOps, cdStop](Vm &v, int argc, Value *a) -> Value {
		if (argc < 1) return Value();
		int op = a[0].s();
		if (floppyOps) op = op >= 0 && op < 15 ? kFloppyOps[op] : -1;
		Value o = argc > 1 ? a[1] : Value();
		auto handleOf = [&](Value obj) { return obj.isInt() ? 0 : prop(v, obj, "nodePtr"); };
		if (S->frozen) {   // a look that leaves no trace (see SoundSystem::frozen): only the button click is heard
			if (op == 8 && !o.isInt() && prop(v, o, "number") == 23) S->playClick();
			return op == 0 ? I(S->masterVolume()) : op == 3 ? I(S->polyphony()) : op == 4 ? I(1) : op == 19 ? I(S->reverb()) : Value();
		}
		switch (op) {
		case 0:   // master volume
			if (argc > 1) S->masterVolume(a[1].s());
			return I(S->masterVolume());
		case 1: case 2: case 5: case 13: return Value();   // mute, restore, suspend, dummy
		case 19:                // global reverb: returns the setting, changes it when given one
			if (argc > 1) return I(S->reverb(a[1].s()));
			return I(S->reverb());
		case 3: return I(S->polyphony());   // the driver's voice count
		case 4: return I(1);    // audio capability
		case 6: {               // init
			int old = handleOf(o);
			if (old) S->dispose(old);
			int h = S->init(prop(v, o, "number"), prop(v, o, "priority") > 0);   // the game gives its sound-effect objects a priority
			setp(v, o, "nodePtr", h);
			setp(v, o, "handle", h);
			return Value();
		}
		case 7:
			S->dispose(handleOf(o));
			if (cdStop(v)) { setp(v, o, "handle", 0); setp(v, o, "signal", -1); }   // the CD interpreter stops it first (see case 9)
			setp(v, o, "nodePtr", 0);
			return Value();
		case 8: {               // play
			int h = handleOf(o);
			int vol = prop(v, o, "vol");
			// the priority is read again at play (1e9e:06bc); a second argument of 1 is Sound's playBed
			S->play(h, prop(v, o, "loop"), vol > 0 ? vol : 127, prop(v, o, "priority"), argc > 2 && a[2].s() != 0);
			return Value();
		}
		case 9:
			S->stop(handleOf(o));
			// The CD interpreter's stop ends the sound for the scripts: handle 0 and signal -1, so Sound's check cues the
			// client as when a song ends (the floppy's does not).
			if (cdStop(v) && !o.isInt()) { setp(v, o, "handle", 0); setp(v, o, "signal", -1); }
			return Value();
		case 10: S->pause(o.isInt() ? 0 : handleOf(o), argc > 2 && a[2].s() != 0, cdStop(v)); return Value();
		case 11: S->fade(handleOf(o), argc > 2 ? a[2].s() : 0, argc > 3 ? a[3].s() : 25, argc > 4 ? a[4].s() : 10, argc > 5 && a[5].s() != 0); return Value();
		case 12: return Value();   // set hold
		case 14: S->setVolume(handleOf(o), argc > 2 ? a[2].s() : 127); return Value();
		case 15: if (argc > 2) S->setPriority(handleOf(o), a[2].s()); return Value();   // priority
		case 16: S->setLoop(handleOf(o), argc > 2 ? a[2].s() : 1); return Value();
		case 17: {                 // update cues
			int sig, inc, mi, se, fr;
			if (S->signalOf(handleOf(o), sig, inc, mi, se, fr)) {
				if (sig) setp(v, o, "signal", sig);
				setp(v, o, "dataInc", inc);
				setp(v, o, "min", mi); setp(v, o, "sec", se); setp(v, o, "frame", fr);
			}
			return Value();
		}
		case 18: S->sendMidi(handleOf(o), argc > 2 ? a[2].s() - 1 : 0, argc > 3 ? a[3].s() : 0, argc > 4 ? a[4].s() : 0, argc > 5 ? a[5].s() : 0); return Value();
		case 20: {                 // update: re-read volume and loop
			int h = handleOf(o);
			S->setVolume(h, prop(v, o, "vol"));
			S->setLoop(h, prop(v, o, "loop"));
			return Value();
		}
		default: return Value();
		}
	});

	// Digital speech (audio001.002) and lip-sync cues (sync resources).
	vm.setKernel("DoAudio", [S](Vm &v, int argc, Value *a) -> Value {
		if (argc < 1 || S->frozen) return Value();
		switch (a[0].s()) {
		case 1: case 2: {   // preload / play
			if (argc < 2) return I(0);
			const int n = a[1].s() & 0xffff;
			if (v.compatRev < 4) return I(S->speechPlay(n));   // before rules 4 both started the clip
			return I(a[0].s() == 1 ? S->speechPreload(n) : S->speechStart(n));
		}
		case 3: S->speechStop(); return Value();
		case 4: S->speechPause(true); return Value();
		case 5: S->speechPause(false); return Value();
		case 6: return I(S->speechPosition());
		case 7: if (argc > 1) S->speechRate(a[1].s()); return Value();
		case 8: if (argc > 1) S->speechVolume(a[1].s()); return Value();
		case 9: return I(1);
		case 10: return I(1);
		default: return Value();
		}
	});

	struct SyncState { std::vector<uint8_t> data; size_t off = 0; bool on = false; };
	auto sync = std::make_shared<SyncState>();
	vm.setKernel("DoSync", [sync, &vm, setp, S](Vm &v, int argc, Value *a) -> Value {
		if (argc < 1 || S->frozen) return Value();
		switch (a[0].s()) {
		case 0: {   // start(obj, number)
			sync->on = false; sync->off = 0;
			if (argc < 3) return Value();
			S->talkerClip = a[2].s() & 0xffff;   // a clip spoken by a talker on screen (proc0_18 with a talker)
			const ResEntry *e = v.resources().find((uint8_t)ResType::Sync, (uint16_t)a[2].s());
			if (e && v.resources().read(*e, sync->data)) { sync->on = true; setp(v, a[1], "syncCue", 0); }
			else setp(v, a[1], "syncCue", -1);
			return Value();
		}
		case 1: {   // next(obj)
			if (!sync->on || argc < 2 || sync->off + 2 > sync->data.size()) return Value();
			auto rd = [&](size_t o) { return (int)(int16_t)(sync->data[o] | (sync->data[o + 1] << 8)); };
			int t = rd(sync->off); sync->off += 2;
			int cue = -1;
			if (t != -1 && sync->off + 2 <= sync->data.size()) { cue = rd(sync->off); sync->off += 2; }
			setp(v, a[1], "syncTime", t);
			setp(v, a[1], "syncCue", cue);
			return Value();
		}
		case 2: sync->on = false; return Value();
		default: return Value();
		}
	});
}

} // namespace jones
