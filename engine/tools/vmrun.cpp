// vmrun <game dir> [max instructions] [trace]: boots the VM and runs the game's `play` method
// headless until it finishes or reaches a kernel function that is not implemented yet.
#include "audio.h"
#include "graphics.h"
#include "kernels.h"
#include "vm.h"
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <string>
#include <vector>

using namespace jones;

int main(int argc, char **argv) {
	if (argc < 2) { fprintf(stderr, "usage: %s <dir> [trace]\n", argv[0]); return 2; }
	ResourceManager rm;
	if (!rm.open(argv[1])) { fprintf(stderr, "%s\n", rm.error().c_str()); return 1; }
	// Headless host: counts frames, optionally dumps a PPM of the screen and stops after N frames.
	struct Headless : Frontend {
		int frames = 0, limit = 0;
		std::string shot;
		const uint8_t *last = nullptr; Palette lastPal;
		void present(const uint8_t *s, const Palette &p) override { frames++; last = s; lastPal = p; if (limit && frames >= limit) throw 1; }
		// EVENTS="poll:type:message:x:y,..." injects an event when the game has polled that many times.
		struct Ev { long at; InputEvent e; };
		std::vector<Ev> script; long polls = 0, pollLimit = 0;
		SoundSystem *snd = nullptr; int soundTicks = 0;
		std::function<void(long)> onPoll;   // test hook
		void waitUntil(int ticks) override {   // keep the sound sequencer running on the virtual clock
			static std::vector<int16_t> buf(735 * 2);
			while (snd && soundTicks < ticks) { snd->render(buf.data(), 735); soundTicks++; }
		}
		bool pollEvent(InputEvent &e) override {
			polls++;
			if (onPoll) onPoll(polls);
			if (pollLimit && polls >= pollLimit) throw 1;
			for (size_t i = 0; i < script.size(); i++)
				if (script[i].at <= polls) { e = script[i].e; script.erase(script.begin() + i); return true; }
			return false;
		}
	} fe;
	if (const char *p = getenv("POLLS")) fe.pollLimit = atol(p);
	if (const char *ev = getenv("EVENTS")) {
		std::string s = ev;
		size_t pos = 0;
		while (pos < s.size()) {
			size_t end = s.find(',', pos);
			if (end == std::string::npos) end = s.size();
			Headless::Ev x{};
			sscanf(s.substr(pos, end - pos).c_str(), "%ld:%d:%d:%d:%d", &x.at, &x.e.type, &x.e.message, &x.e.x, &x.e.y);
			fe.script.push_back(x);
			pos = end + 1;
		}
	}
	if (const char *l = getenv("FRAMES")) fe.limit = atoi(l);
	SoundSystem snd(rm);
	fe.snd = &snd;
	Graphics gfx(rm);
	gfx.setFrontend(&fe);
	Vm vm(rm);
	auto dump = [&] { for (auto &l : vm.stubLog()) printf("stubbed: %s\n", l.c_str()); };
	try {
		vm.boot();
		registerKernels(vm);
		registerGraphicsKernels(vm, gfx);
		registerSoundKernels(vm, snd);
		auto svc = registerSaveKernels(vm, gfx, getenv("ASSETKEY") ? getenv("ASSETKEY") : "test");
		svc->chooser = [](const std::vector<SaveInfo> &l) { return l.empty() ? std::string() : l[0].path; };
		if (const char *sf = getenv("SAVEFLOW")) {   // "savePoll:restorePoll": drive the game's own save and restore paths
			long sp = 0, rp = 0;
			sscanf(sf, "%ld:%ld", &sp, &rp);
			fe.onPoll = [&, sp, rp](long n) {
				if (n == sp || n == sp + 8000) vm.send(vm.global(1), "save");
				if (n == rp) vm.global(529) = I(1);
			};
		}
		if (argc > 2 && !strcmp(argv[2], "trace")) vm.setTrace([](const std::string &s) { puts(s.c_str()); });
		bool stub = argc > 3 && !strcmp(argv[3], "stub");
		vm.setStubMissing(stub);
		Value game = vm.gameObject();
		printf("game object: %s\n", vm.describe(game).c_str());
		vm.send(game, "play");
		printf("play() returned after %llu instructions\n", (unsigned long long)vm.instructionsExecuted());
		dump();
	} catch (const RestartGameRequested &) {
		printf("the game asked to restart (RestartGame)\n");
	} catch (const RestoreRequested &r) {
		printf("restore requested: %s\n", r.file.c_str());
		Graphics gfx2(rm);
		gfx2.setFrontend(&fe);
		Vm vm2(rm);
		vm2.setStubMissing(true);
		vm2.boot();
		registerKernels(vm2); registerGraphicsKernels(vm2, gfx2); registerSoundKernels(vm2, snd); registerSaveKernels(vm2, gfx2, getenv("ASSETKEY") ? getenv("ASSETKEY") : "test")->chooser = nullptr;
		fe.onPoll = nullptr;
		fe.pollLimit = fe.polls + 6000;
		try {
			std::string err;
			if (!resumeFromSave(vm2, r.file, &err)) printf("RESTORE FAILED: %s\n", err.c_str());
		} catch (int) { printf("restored game running ok (%ld polls)\n", fe.polls); }
		catch (const VmError &e) { printf("RESUME ERROR: %s\n", e.what()); }
		if (const char *out = getenv("SHOT")) {
			FILE *f = fopen(out, "wb");
			fprintf(f, "P6\n320 200\n255\n");
			for (int i = 0; i < 320 * 200; i++) { uint8_t px = fe.last[i]; uint8_t c[3] = {fe.lastPal.r[px], fe.lastPal.g[px], fe.lastPal.b[px]}; fwrite(c, 1, 3, f); }
			fclose(f);
		}
	} catch (int) {
		printf("stopped after %d frames, %llu instructions\n", fe.frames, (unsigned long long)vm.instructionsExecuted());
		if (const char *out = getenv("SHOT")) {
			FILE *f = fopen(out, "wb");
			fprintf(f, "P6\n320 200\n255\n");
			for (int i = 0; i < 320 * 200; i++) { uint8_t px = fe.last[i]; uint8_t c[3] = {fe.lastPal.r[px], fe.lastPal.g[px], fe.lastPal.b[px]}; fwrite(c, 1, 3, f); }
			fclose(f);
			if (getenv("DUMPIDX")) { FILE *g = fopen(getenv("DUMPIDX"), "wb"); fwrite(fe.last, 1, 320 * 200, g); fclose(g); for (int i = 0; i < 256; i++) printf("%d:%02x%02x%02x ", i, fe.lastPal.r[i], fe.lastPal.g[i], fe.lastPal.b[i]); puts(""); }
		}
		dump();
		if (getenv("SAVETEST")) {   // round-trip the VM data through a fresh VM, then resume the game loop there
			std::vector<uint8_t> s1 = vm.saveState();
			fe.pollLimit = fe.polls + atol(getenv("SAVETEST"));
			Graphics gfx2(rm);
			gfx2.setFrontend(&fe);
			Vm vm2(rm);
			vm2.setStubMissing(true);
			vm2.boot();
			registerKernels(vm2);
			registerGraphicsKernels(vm2, gfx2);
			registerSoundKernels(vm2, snd);
			std::string err;
			if (!vm2.loadState(s1, &err)) { printf("LOAD FAILED: %s\n", err.c_str()); return 1; }
			std::vector<uint8_t> s2 = vm2.saveState();
			printf("state %zu bytes, round trip %s\n", s1.size(), s1 == s2 ? "identical" : "DIFFERENT");
			try {
				Value g2 = vm2.global(1);
				vm2.send(g2, "replay");
				while (vm2.global(4).isZero()) { vm2.send(g2, "doit"); vm2.global(19) = vm2.callKernelByName("Wait", {vm2.global(3)}); }
			} catch (int) { printf("resumed ok for %ld polls\n", fe.polls); }
			catch (const VmError &e) { printf("RESUME ERROR: %s\n", e.what()); }
			if (const char *out = getenv("SHOT2")) {
				FILE *f = fopen(out, "wb");
				fprintf(f, "P6\n320 200\n255\n");
				for (int i = 0; i < 320 * 200; i++) { uint8_t px = fe.last[i]; uint8_t c[3] = {fe.lastPal.r[px], fe.lastPal.g[px], fe.lastPal.b[px]}; fwrite(c, 1, 3, f); }
				fclose(f);
			}
		}
	} catch (const KernelMissing &k) {
		printf("STOPPED at unimplemented kernel function #%d %s after %llu instructions\n%s\n", k.id, k.name.c_str(),
		       (unsigned long long)vm.instructionsExecuted(), k.detail.c_str());
		dump();
		return 3;
	} catch (const VmError &e) {
		printf("VM ERROR after %llu instructions: %s\n", (unsigned long long)vm.instructionsExecuted(), e.what());
		dump();
		return 1;
	}
	return 0;
}
