#pragma once
#include "vm.h"
#include <functional>
#include <memory>
namespace jones {
// Registers every kernel function implemented so far. Anything missing raises KernelMissing.
void registerCoreKernels(Vm &vm);
// The values of every node of a kernel list, in order.
std::vector<Value> listValues(Vm &vm, Value list);
void registerKernels(Vm &vm);
class Graphics;
class SoundSystem;
class Graphics;
// Thrown out of the game loop when the player restores a saved game; the host rebuilds the VM and loads `file`.
struct RestoreRequested { std::string file; };
// Thrown by RestartGame: the host builds a fresh game, hands it the old VM's memorySegment and sets `restarting`.
struct RestartGameRequested {};

struct SaveInfo {
	std::string path, desc;
	long long time = 0;   // unix seconds
	int week = 0;
};

// Unlimited saved games for the single-player game. The game's own Save/Restore menu items go through here:
// every save is a new file (nothing is overwritten), and restoring asks the host to pick one from the list.
class SaveService {
public:
	std::string key;                                   // identifies the game data a save belongs to
	std::function<std::string(const std::vector<SaveInfo> &)> chooser;   // host UI: returns the chosen path, "" to cancel
	std::vector<SaveInfo> list() const;                // newest first, only saves that match `key`
	bool disabled = false;   // online games: nothing is ever saved to disk (the server holds the game)
	void requestSave(const std::string &desc, bool needsGame = false) { if (disabled) return; pending = true; pendingDesc = desc; pendingNeedsGame = needsGame; }
	bool pendingNeedsGame = false;   // wait until a game is set up (the player object exists): intro screens can't be restored
	bool pending = false;
	std::string pendingDesc;
	std::function<void(const std::string &path)> afterSave;   // one-shot: called with the file once the pending save is written
	bool cdLogic = false, detailFixed = false;
	int lastWeek = -1;                                 // for the automatic save at the start of each week
};
std::string describeSave(const SaveInfo &s);   // "date time  description"
std::shared_ptr<SaveService> registerSaveKernels(Vm &vm, Graphics &gfx, const std::string &assetKey);
// Re-enters the game after a restore: loads the file, redraws via Game.replay and runs the main loop.
// Returns false (with err) if the file does not fit the loaded game data.
bool resumeFromSave(Vm &vm, const std::string &file, std::string *err);
void registerSoundKernels(Vm &vm, SoundSystem &snd);
// House rules layered over the original game (see rules.cpp).
void registerRules(Vm &vm, Graphics &gfx);
// Everything that must be identical on every machine for the same inputs: the Random generator (seedable and saved in
// save games), the wait counter and the wall-clock base. Register after the other kernels (it appends to the save data).
void registerDeterminism(Vm &vm, Graphics &gfx);
void registerMotionKernels(Vm &vm, Graphics &g);
}
