# Jones in the Fast Lane port: findings

## Layout
- `jonescd/`: original CD game files (gitignored, user-supplied).
- `re/`: decompiled pseudocode + full listings of every EXE, DLL, COM and DRV in jonescd/ and jonesfloppy/ (4,277 functions; rea + Ghidra), symbolized listings of every SCI script in both builds, and the sluicebox reconstruction. Index in `re/README.md`. All of `re/` is git-ignored.
- Reference scripts (not in repo, no license): `sluicebox/sci-scripts`, folders `jones-cd-dos-1.0`, `jones-dos-1.000.060` (VGA floppy), `jones-dos-1.000.060-ega`.

## Tooling (user space, ~/tools)
Node 22.23.5, JDK 25.0.5.1, Ghidra 12.2, rea 7.0.0 (source in `~/tools/rea-src`). Environment:
`PATH=~/tools/jdk-25.0.5.1+2/bin:~/tools/node-v22.23.5-linux-x64/bin:$PATH`, `JAVA_HOME`, `GHIDRA_INSTALL_DIR=~/tools/ghidra_12.2_PUBLIC`, `REA_GHIDRA_STARTUP_TIMEOUT_MS=900000`.
`rea setup` was NOT run, since it edits `~/.claude.json`.

## Interpreter (scidhuv.exe, MZ, rea + Ghidra MzLoader, x86 real mode)
- 62 code segments, 629 procedures, 82 strings.
- Classic SCI: hunk/heap allocators, `RESOURCE.MAP`/`RESOURCE.CFG`, `AUDIO%03d.MAP`, `CDAUDIO.MAP`, `INTERP.TXT` for error text. Banner: "Script Interpreter, (C) 1987 Sierra, Stephenson/Heitman/Ghenis".
- `scijones.exe`/`setup.exe` are NE (Windows): rea refuses them, so they were decompiled with Ghidra headless (`re/tools/DecompileAll.java`).
- TODO: decompile the kernel function table (`rea decompile`) to pin the exact SCI version.

## Game logic (from sci-scripts, CD build, 70 scripts, ~26k lines)
- Script 1 = `room1.sc`: `class Player` (line ~588) holds ALL per-player state: cash, bankBal, loanBal, netWorth, stats (mon/hap/edu/car + goals), job (worksAt, wage, jobKey), education, rent, `livesAt`, `consumables`, `durables`, `investments`, `turnedOver`. Methods `startTurn`, `endTurn`, `doit`.
- `players` (List, script 1 export 2) holds 1 to 4 Player instances (`player1..4`). `global302` is the current player.
- Turn start: `Player.startTurn` runs `startTrn` (script 111) after `economicIndex` (107). Turn end is `Player.endTurn`. `startTrn.sc` handles per-turn events per player (scandals, wages, rent).
- Globals are mostly unnamed (`globalNNN`). Name them as they're traced.

## Multiplayer hook candidates
1. Serialize `Player` fields and `economicIndex` state at `endTurn` and send them to the other peers.
2. Gate `Player.startTurn` and the input loop on "is it my seat?".
3. Make the economy RNG host-authoritative.

## Direction change (standalone engine)
Decision: the engine must NOT depend on ScummVM. Chosen: clean-room SCI1.1 bytecode interpreter, C++17 + SDL2, in `engine/` (CMake).
- `scummvm/` (gitignored clone) and `build/scummvm` are a reference-only prototype. Its `JonesNet` module (ENet, `engines/sci/engine/jones_net.*`) proved the design: host assigns seats, a text snapshot of the 4 `Player` objects (plain-int properties) is exchanged at `startTurn`. A CD host accepted a floppy client and assigned seat 1 in a headless test. Seat gating and gameplay-level sync are NOT verified. Do not copy ScummVM code (GPL).
- `engine/src/resource.*`: resource map and volume reader. Map entries are 6 bytes (id = type<<11 | number; packed u32 = volume/offset). Floppy packs 6/26 bits, CD packs 4/28, and the loader auto-detects by validating against the real volumes. Volume header is 8 bytes: id, packed size (+4), unpacked size, method.
- `engine/tools/resdump <dir>` results: CD = 812 resources, all method 0 (uncompressed), 70 scripts, 543 sync (voice). Floppy = 299 resources: method 0 x26, method 1 (LZW) x7, method 2 (Huffman) x266, 85 scripts.

## Next milestones
Done: decompressors, script loader, VM core, kernels, graphics, sound, SDL host, menus, saves, online client, take-a-turn and live play with chat, recaps, watching from the start, mid-turn resume and game end (below; play-phase tested with 2 and 3 clients). Remaining: skipping absent players (client side), the asset mix/match polish, CD red-book audio. See RESUME.md (local) for the live checklist.

## Multiplayer server (server/, Python 3 stdlib + sqlite3)
Approved design: live (lobbies/quick-match, long-poll events) and take-a-turn (async inbox) modes share one game/turn model; server is a turn store (state blobs, hash chain, optimistic `base_seq`), not a rules simulator. Name + password accounts (scrypt), bearer tokens, served behind an nginx reverse proxy at `/jones/` (see server/deploy).
- Code: `server/jonesd.py` (HTTP + routes), `service.py` (games/turns/matchmaking), `auth.py`, `db.py`, `schema.sql`, `tools/bot.py` (N-player bot games), `tests/test_server.py` (32 tests, all passing).
- Bot runs (live + async, 2/3/4 players, 10 turns each): all PASS (identical logs, valid hash chain, strict seat order).
- Rate limits matter for client design: auth is 10 req/min per IP; everything else 10 req/s (burst 40). Use long-poll, not tight polling loops.
- Skipping/forfeit: the server can skip an absent player's live turn after `turn_timeout`, but the client neither calls it nor can load a game holding a `skip` turn yet (a skipped turn needs a defined meaning in the replay). Abandoned async games are not handled.

## Decompressors (done, verified)
`engine/src/decompress.*`: in these SCI1 volumes method 1 = Huffman (embedded tree, MSB-first bits, nibble child offsets, right-offset 0 = escape + 8 literal bits, terminator = header byte | 0x100) and method 2 = LZW (9-12 bit codes, MSB-first, 0x100 reset, 0x101 end, code width grows one entry early). Note this is the reverse of SCI0's numbering. `engine/tools/resverify <floppy> <cd>` decodes every resource: all 299 floppy resources decode to their exact declared size, and 103 are byte-identical to the CD's (evidence that the decoders are right, not just size-consistent).

## Game restart (RestartGame, MemorySegment, GameIsRestarting)
The game's own Restart (menu / F9 "Restarting?", and "play another game?" at the end) stores two digits with `MemorySegment 0`, sets a flag that makes `Game.doit` call `restart`, which calls `RestartGame`. The kernel throws `RestartGameRequested`; the host builds a fresh VM, copies the old `Vm::memorySegment` over and sets `Vm::restarting`. `GameIsRestarting` returns the flag (any argument clears it: the game passes 0 at the end of each cycle), so `Game.init` skips GetCWD and the main script reads the digits back with `MemorySegment 1` and goes straight to room 1 (the Play/Restore/Demo menu), skipping the intro. Before this the kernels were silent stubs and Restart did nothing. Tested in the rig: 2-player game, F9, Yes -> title menu, then a new game starts normally. Also added: ReadNumber, MemoryInfo (reports plenty), ValidPath (directory exists), SetDebug (no-op).

## Picture brush patterns (`Painter::brush` in `src/gfx.cpp`)
From the DOS interpreter's picture code (same in scidhv, scidhuv, sciv256 and scijones). Jones's own pictures never use pattern opcodes, so this only matters for correctness.
- Opcodes F4 (short relative), FD (medium relative) and FA (absolute) all read a texture byte before each point when the pattern flags have 0x20 and a non-zero size (we used to skip it for F4 and read it at size 0).
- A size-s pattern is a box 2s+2 wide and 2s+1 tall, its corner clamped into the screen (x - s to 0..320-(2s+1), likewise y), so the rightmost column can spill onto the next row. Flag 0x10 = box, else round, using the interpreter's per-size row masks (size 5 stores 12 rows but 11 are read).
- Texture: an 8-bit shift register seeded with texture|1; per pixel shift right, XOR 0xB8 on carry, paint when the low two bits are 1 0. In a round pattern it only advances inside the circle.

## PC speaker music (`SpeakerSynth` in `src/square_synth.cpp`)
From std.drv (CD 1461 bytes, floppy 1352; same logic). Info call: no patch, device id 0x12, 1 voice.
- One channel owns the speaker: controller 75 > 0 gives it (silencing the old owner), 75 = 0 from the owner frees it. Only the owner's note-ons and bends count; note off stops the tone whatever channel sends it, if the note matches. Controller 78 = play that note now; 123 from any channel stops it.
- No velocity, envelope or level: controller 7 = 0 from any channel silences it and blocks new notes until a non-zero controller 7.
- Pitch: notes 24-119, index (note-24)*4 +- bend (|value-0x2000| / 0xAB quarter semitones, at most 11 3/4 semitones); a bent index under 24 or over 0x1DC plays nothing. PIT divisor = 1331000 / table[index]; the table runs about 0.6% sharp (A4 = 442.8 Hz). The floppy table ends at note 117 (notes 118-119 read the driver's own variables there); we use the CD table.
- Velocity-0 note-ons reach the driver as note offs (the interpreter converts them).

## AdLib music (`src/adlib_synth.*`)
From adl.drv (CD revision 8070 bytes, floppy revision 8033 bytes), re-implemented on our OPL2 emulator. Info call: patch 3, device id 0, 9 voices.
- Same channel/voice scheme as CMS (controller 75, pending voices, round robin, steal the oldest by time since note on). Note off is a key-off: the voice is free again at once (the OPL release runs on). Notes outside 12-107 are ignored; velocity and cc7 are halved to 0-63.
- Instruments: patch.003 = 48 x 28 bytes (the driver accepts a second 48 after an 0xABCD marker; Jones has none). Per operator 13 bytes {ksl, mult, feedback, attack, sustain level, sustain (EG type), decay, release, output level, AM, vibrato, KSR, connection}, then 2 waveforms. Connection byte 0 = additive (both operators scaled by volume). An instrument is loaded into a voice at note start only when the channel's program differs from what the voice holds.
- Pitch: index = note*4 +- bend in quarter semitones, bend = |value-0x2000| / 0xAA (CD) or 0xAB (floppy), up to 12 semitones. F-number from a 48-entry octave table, block = index/48 - 1 (min 0); index >= 0x1FC leaves the voice untouched. The table is about 0.5% flat (A4 = 437.7 Hz) in the original too.
- Level: a = ((cc7/2 + 1) * (velCurve[vel/2] + 1)) >> 6, a = (a * (master + 1)) >> 4, minus 1. CD: through a second curve, TL = 63 - curve[a] * (63 - patch TL) / 63. Floppy: its own (steeper) velocity curve and no second curve. Carrier always, modulator only for additive instruments; KSL kept.
- Pitch bend is kept per channel by the CD driver and per voice by the floppy one. The revision follows the sound data in use (map layout 4/28 = CD).
- Before this the synth bent only +-2 semitones and used a dB volume formula; its resampler also dropped OPL samples at every audio chunk (fixed).

## CMS and Tandy music (`src/square_synth.*`)
Behaviour taken from the drivers' disassembly (cms.drv, tandy3v.drv, ibmps1.drv; same in floppy and CD) and re-implemented; the chips are emulated at register level.
- Driver entry table: 0 info (AL = patch 101, CH = device id 9 CMS / 0x13 Tandy, CL = voices 12 / 3), 1 init (loads the patch), 2 terminate, 3 60 Hz service, 4 note off, 5 note on, 7 controller, 8 program, 10 pitch bend, 11 reverb (no-op), 12 master volume, 13 sound on/off, 17 query. Registers: AL = channel, CH = note/controller, CL = velocity/value.
- patch.101 (both drivers): 128 u16 offsets by program, then envelopes of {level 0-15, ticks} pairs; ticks 0xFE = hold until note off, level 0xFF = note ends. A step lasts ticks+1 service calls.
- Voices belong to channels: controller 75 (0x4B) sets a channel's voice count; voices that cannot be given wait as "pending" until some come free. A note goes round-robin through the channel's voices from the last one used: a free one at once, else the oldest (released voices rank above held ones by 0x8000 + time since release). Notes outside 0x15-0x74 are ignored. Sustain (64) keeps released notes held; 123 silences the channel.
- Level = velocity table[vel>>3] x (cc7>>3, min 1) / 15 x envelope / 15 x master / 15, at least 1 when not zero. CMS pan: p = cc10>>2; p >= 16 scales left by (31-p)/15, else right by p/15. Tandy writes attenuation 15 - level.
- Pitch in quarter semitones: bend amount = |value - 0x2000| / 0xAA (up to 48 = 12 semitones). CMS index (note-0x15)*4, octave = index/48, frequency register from a 48-entry table (7.159 MHz chips). Tandy folds the note into 0x2D-0x77 by octaves and takes the divisor from a 297-entry table (3.579545 MHz). Both tables are copied exactly: they differ by one from the clean formulas in places.
- Channel headers in the sound resource: byte 2 = priority << 4 | voice count. The sound system hands voices out like the interpreter: effects before music, newer sounds before older, channels by priority (higher first), and sends controller 75 to the synth.
- Checked: pitch of single notes over five octaves (110 Hz to 1760 Hz, bend +-12 semitones), whole songs render with no clipping, voices move from music to an effect and back. Not listened to on real hardware.

## Requirement: switch / mix CD and floppy assets (user request)
- Hotkey to switch asset set live, and a menu to mix and match per category.
- Feasibility data (floppy vs CD, by resource type; same type+number): view 38 same / 54 differ; pic 6/1; script 0/85 (all differ); text 32/18; sound 1/34; vocab 11/3; font 9/0; cursor 3/0; palette 1/0; patch 2/1. Every floppy id exists on the CD (the CD adds 1 script, 2 text, 543 `sync` voice-sync). So the id spaces line up and a per-category source is mechanically possible.
- Design: ResourceManager gets several sources and a per-category policy: Logic (script, vocab, text/messages), Graphics (view, pic, palette, font, cursor), Sound (sound), Speech (sync + audio map, CD only). Hotkey cycles presets (all-floppy, all-CD, CD graphics + floppy logic, ...); menu sets each category.
- Constraints to respect: (1) Presentation categories (graphics, sound, speech) can be swapped live by flushing resource caches. (2) Logic (scripts) cannot be swapped mid-run safely because script state is in the VM; do it at a turn boundary by serialising the canonical game state, restarting the VM with the other script set, and re-applying the state (same machinery multiplayer needs). (3) Mixing graphics from one build with scripts from the other may misplace or mis-size sprites where the 54 differing views have different cels; must be tested empirically and may need per-view fallbacks. (4) Multiplayer: everyone in a game should use the same logic set; graphics/sound/speech can differ per player. Server `asset_kind` should therefore mean the logic set.

## Requirement: a sound option for every type of sound output Jones supports (user request)
One selectable device per output TYPE (not per driver file). Source: drivers shipped in `jonescd/` and `jonesfloppy/`, `jonescd/readme` config table, `std/mt32/sndblast/tandy/disney/ps1` config files. Jones picks two independent drivers: `soundDrv` (music) and `audioDrv` (speech / digital effects), plus a Windows MIDI path.

Music (soundDrv):
1. AdLib / Sound Blaster FM / Pro AudioSpectrum (ADL.DRV, SNDBLAST.DRV, PROAUDIO.DRV): same OPL2 FM family, one option. Needs an OPL emulator.
2. Roland MT-32 / LAPC-I / CM-32L (MT32.DRV): needs an MT-32 emulator and the user's own ROMs; fall back to General MIDI if absent.
3. General MIDI (the Windows/MPC build's MIDI Mapper path; readme describes "base-level" vs "extended" synthesizer): via a soundfont synth or the OS MIDI port.
4. Creative Music System / Game Blaster (CMS.DRV): SAA1099 emulation (done, see "CMS and Tandy music").
5. Tandy 3-voice (TANDY3V.DRV): SN76496 emulation (done, same section).
6. IBM PS/1 Audio (IBMPS1.DRV): the Tandy driver logic with other I/O ports, so it shares the `tandy` output; its DAC is separate.
7. PC speaker (STD.DRV): square-wave single voice.
Speech / digital effects (audioDrv, CD build only; the floppy build has no speech):
8. Sound Blaster DAC (AUDBLAST.DRV), 9. Tandy DAC (AUDTANDY.DRV), 10. IBM PS/1 DAC (AUDPS1.DRV), 11. Disney Sound Source (AUDDISNY.DRV): all play `audio001.002`; each can emulate its original sample rate/bit depth, plus a "full quality" setting.
12. CD-Audio (AUDCDROM.DRV): red-book tracks via `cdaudio.map`; only usable if the user still has the CD audio tracks (not in the copied files).
Plus: None / mute for each group.

Facts from the sound resources (device id -> number of sounds with a track): floppy (34 sounds): 0x00:34, 0x09:34, 0x0C:34, 0x12:33, 0x13:34. CD (34 sounds): 0x00:34, 0x06:8, 0x09:34, 0x0C:34, 0x12:34, 0x13:34, 0x16:8. So the CD adds two device ids (0x06, 0x16) on 8 sounds, which fits the Windows base-level/extended MIDI. The id -> device mapping above (0x00 FM, 0x09 CMS, 0x0C MT-32, 0x12 speaker, 0x13 Tandy/PS1) is INFERRED from SCI convention and must be confirmed in the engine by decoding the tracks (e.g. channel/patch structure) and by listening. One sound on the floppy (33/34) has no 0x12 speaker track and needs a fallback.
Design: a SoundDevice registry (type, name, needs-ROM flag, which sound-resource device id it consumes, which drivers it replaces); the Sound settings menu lists the registry, greys out options whose data or ROMs are missing, and falls back to the nearest device when a track is absent. Works independently of the CD/floppy asset choice.

## Script loader (done, verified on both builds)
`engine/src/script.*`, `engine/src/vocab.*`, `engine/tools/scriptcheck <dir>`.
- Script resource = blocks `u16 type, u16 size (incl. 4-byte header)`, type 0 ends. Types: 1 object, 2 code, 3 synonyms, 4 saids, 5 strings, 6 class, 7 exports, 8 relocation, 9 preload, 10 locals (raw initial local-variable words).
- Exports: `u16 count` then entries. CD build: 4 bytes each (offset + zero word). Floppy build: 2 bytes each. Parser infers the stride from the block size.
- Relocation: `u16 count` then offsets of words holding script-relative pointers (CD build has an extra leading zero entry).
- Object/class block body: `0x1234`, localsOffset, methodTableOffset, propCount; then propCount property values (species, superClass, -info-, name, ...); classes ALSO have propCount selector ids; then the method table at (offset of the propCount word + methodTableOffset): `u16 count, count selector ids, u16 zero, count code offsets`. Instances have no selector-id array. Verified by decoding the root class: props species/superClass/-info-/name, methods new/init/doit/dispose/showStr/showSelf/perform/isKindOf/isMemberOf/respondsTo/yourself.
- vocab 997 = selector names (u16 count-1, then u16 offsets to length-prefixed strings): CD 501, floppy 485. vocab 999 = kernel names, NUL-separated, 117 functions, IDENTICAL on both builds (so one kernel implementation serves both).
- Results: CD 70/70 scripts parse (532 objects, 75 classes, 771 methods, 99 exports); floppy 85/85 (618 objects, 90 classes, 854 methods, 116 exports); all selector ids in range.
- The floppy map lists 33 resources twice (once per disk); all duplicates are byte-identical. `ResourceManager::find()` returns the first.

## VM core (milestone 1)
- `engine/src/opcodes.*` opcode table (send/self take a byte-only operand), `tools/disasm` sweeps every code block: 0 misaligned / 0 unknown opcodes on CD (385 blocks) and floppy (441).
- `engine/src/vm.*` interpreter: Value{seg,off}, script segments with relocation-flagged pointers, objects/clones, send/super/self, call/callb/calle/callk, property ops, lea, &rest. `kernels.cpp` holds implemented kernels; missing ones raise KernelMissing with args + call stack.
- `tools/vmrun <dir> [trace]` boots script 0 and sends `play`. Currently runs Game.play -> init and stops at the first unimplemented kernel `DoSound(12)` (script 0 init) on CD; next: implement kernels as hit (DoSound, graphics, lists, strings...).

## Multiplayer design (decided with the user)
- Live mode: the Pi server relays moves in real time between players who are online together (long-poll events, ready/skip/timeouts).
- Take-a-turn mode: turns live in the server's SQLite database (one snapshot per turn); players pick them up whenever they open the game. Same API, logins and chat for both.
- No web page: accounts are created in the game (Esc menu > Online, still to build). Chat is per game (`POST /games/{id}/chat`, delivered as `chat` events).

## Test builds: F10 gameplay recorder
- `build-win.sh` (and CMake, `JONES_TEST_BUILD`, default ON) make a TEST BUILD: F10 starts/stops a recording. `RELEASE=1 tools/build-win.sh` leaves it out.
- F10 waits for a safe point inside a game (global 302, the player object, must exist: intro snapshots do not restore), writes `start.sav`, records every event handed to the game (`inputs.txt`, rig `dump` format, poll numbers counted from the snapshot) and the pointer track (`mouse.txt`); F10 again writes `end.sav` and `info.txt`. A blinking red square marks recording. Output: `recordings/rec-YYYYMMDD-HHMMSS/` next to the exe.
- Replay headless: `rig.sh cmd "load <dir>/start.sav" "replay <dir>/inputs.txt" "run N"` (the rig now takes a file path in `load`, resets its poll counter, and replays `mouse.txt` beside the inputs).
- Checked: a recording replays to the same game state (Employment Office); pointer/animation phase differ from `end.sav`, exact state comparison waits for the determinism work (seeded RNG, fixed clock base, VM-clock sound cues).

## Live games: play-token handshake
- `POST /games/{id}/handshake` -> `play_token` (per seat, only its sha256 stored, replaced on every handshake). Live games need `X-Play-Token` on ready, start, skip, turns, chat and events; async games and finished games do not. Matchmade games stay in the lobby and start when every seat has shaken hands and readied (`games.auto_start`).

## House rules (src/rules.cpp)
- `Graphics::eventFilter` sees every input event before the game and can drop it; `Graphics::notice` lets the host show a message (jones: modal "HOUSE RULE" box; rig: prints `NOTICE:`).
- Goal points: the goal screen (script 236 on the CD build, found at run time by its object names) holds four slider objects `wealthStar`, `happyStar`, `educationStar`, `careerStar`; each has `goalValue` (0-100) and "Goal Points = N" is their sum. Global 507 is the current player index (0 = player 1). Player 1's total is remembered when they confirm (saved in save games); later players' NEXT/PLAY (mouse press/release over `exButton`, or Enter) is refused while their total is lower.
- The game keeps the previous player's slider positions when the next player's goal screen opens.
- Rig additions: `obj g<N>|seg:off`, `objs <script>`, `down/up x y` (drags), `load <path>` for recordings.
- Opponents' goals on the goal screen (player 2 onward): a coloured mark beside each meter where each earlier player set that goal (player 1 black, 2 green, 3 orange, 4 yellow, picked as the nearest entries of the palette loaded at that moment; players 1 and 3 point in from the left of the bar, 2 and 4 from the right; numbers beside the marks when two earlier players, colour only with three), plus a top strip with the colour key and "NEED n  YOU m". `Graphics::overlay` draws it over presented frames only; `Graphics::frameHook` refreshes the data inside the VM (no VM calls during present). Slider geometry comes from each star's track rectangle (`nsLeft/nsRight/nsTop/nsBottom`) + the dialog origin. Levels are captured when a player confirms and saved with save games. Font: `src/font5x7.h`. Online play will feed the same table from the server and set `Graphics::playerLabel` to account names. Checked on the CD build only.
- Goal rules and marks are ONLINE ONLY: `Graphics::houseRules` defaults to false (hot-seat plays exactly as the original: it carries the previous player's slider positions over but enforces no minimum - verified, the original accepts 170 points after player 1's 250). The online code sets it true; the rig enables it with `JONES_HOUSE_RULES=1`.

## Determinism (replay) - verified
- Sound runs on the game clock: `SoundSystem::setExternalClock(true)` + `advanceTo(tick)` (called from `SdlFrontend::waitUntil` via `setTickHook`, and at the end of every wait) advance sequencers, cues, elapsed times and the speech position; the audio thread only renders. `SoundSystem::reset()` at every build()/restore drops stale sounds (their elapsed times used to leak into game objects such as aSong.sec/frame).
- `registerDeterminism`: Random (seedable via `vm.seedRandom`), zero-wait counter and wall-clock base (`Graphics::zeroWaits/timeBase`) are saved in save games (appended provider blobs; `Vm::loadState` now accepts saves with fewer provider blobs, so older saves still load).
- The F10 recorder restores its own start.sav right after writing it, so the live game and a replay begin identically; the end snapshot is requested from the poll tap at an exact poll (`end request poll` in info.txt) and the rig requests it at the same poll when it replays.
- Test: record in the real window (xvfb), then in the rig `load start.sav`, `replay inputs.txt`, `run N`; the end snapshot body (after the save header) is byte-identical to the recording's end.sav (117487 bytes), and two replays are identical to each other.

## Turn boundary (found by disassembly)
- Global 302 = active player object (player1..player4). Script 1 (~0x1505-0x153d) advances it: loops over `players`, skips entries with `playing`=0, stores the next player in 302. Script 237 (0x3ba) and script 238 also set it during setup; script 1 (0x149b, 0x153d) zeroes/advances it.
- A turn ends exactly when global 302 changes; in a 1-player game it never changes (week rolls over instead, global 372).
- Rig: `names <text>` lists every script object whose name contains the text.
- Turn-intro splash (big "1" corners) ignores clicks in the rig; the 1-player log passes it, so likely needs the speech/sound to finish on the game clock.

## Take-a-turn play (engine/tools/turnplay.h)
- A game is one deterministic timeline. The client builds a fresh VM, seeds `Random` with `0x4a6f6e00 + gid` and fixes `Graphics::timeBase` (`1700000000 + gid*3600`), resets the poll counter, then feeds it inputs.
- Setup turns come first: segment k (k < players) is seat k choosing goals and ends when the goal screen (dialog `select3`) closes. The title, player count and each character are clicked through unseen (turbo, recorded as normal input) from the lobby's seats and avatars. After that a turn ends at the first poll where global 302 changes to a different non-zero player. Segment k belongs to seat k % players.
- Per poll, `SdlFrontend::pollEvent` calls the poll hook (before it picks the event) then either takes the event from an input source (replay) or from the keyboard/mouse (live, logged by the tap). An event belongs to the segment current when it was handed over.
- Upload (`POST /games/<id>/turns`): `state = {v:2, end:<poll>, hash:<digest of integer globals 0..699>, log:<base64 of a compact binary log>}`. The binary log is varint poll deltas + type/message/modifiers/x/y for events and zig-zag pointer deltas for mouse moves. No zlib (mingw build has none); a typical turn is under 1 KB.
- Replay: segments before my last own turn are fast-forwarded (turbo: no pacing, frames shown every 100 ms, sound muted). Segments since my last turn (all of them if I have not played) are watched: normal speed within 4 s after an action and 0.75 s before the next one, everything else turbo (idle time removed). At each end the poll number and digest must match the log, else "out of step" and the player is sent back to the title.
- Waiting for the opponent is a modal menu inside the poll hook that polls `GET turns?since=N` every 3 s; leaving does not lose anything (the game is replayed from the server next time).
- Online games disable Save/Load, the recorder and house-rule-free play; `gfx->houseRules` and `playerLabel` (account names) are set.
- Tested: two clients (alice, bobby) on a local server under Xvfb + xdotool: alice plays setup + turn 1 and uploads, bobby replays it (digest matched), plays turn 2, alice replays both and is live in week 2.
- Since done: chat during play, live relay, game end/final flag, mid-turn resume (see "Live relay and game end"). Not done: seat-ordered goal setup using global 507.

## Bugs found while building it
- `GetSaveDir` kept a function-static `Value` pointing into the previous Vm's scratch memory, so after any rebuild in the same process (restore, new game) it overwrote the first heap cell (a list): sprites vanished. Now per-Vm.
- `Graphics`'s destructor clears the frontend's `refreshPointer`; build the new Graphics only after resetting the old one (`gfx.reset()` first).
- Menu navigation/clock: the intro skip is a click; the 2-player turn splash is the board with the player's figure and the game accepts clicks on buildings straight away.
- Rig: `newgame` throws the running game away and rebuilds in-process (this is how the GetSaveDir bug was reproduced); `names <text>` lists script objects by name.
- Known: the software GL renderer (Mesa llvmpipe under Xvfb) segfaults inside SDL after minutes of redraw; not seen on real displays. Test runs use `SDL_RENDER_DRIVER=software`, which avoids it.

## Menu bar, host menu, middle mouse (2026-12)
- The game's bar (Menu.sc) is driven by kernels AddMenu/SetMenu/GetMenu/DrawMenuBar/MenuSelect in `gfx_kernels.cpp`. Item codes: 257 About, 258 Help, 513 Save, 515 Restore, 517 Quit, 518 Restart, 769 Delete player, 770 speed, 771 graphics detail, 773 volume, 774 messages, 1025 Statistics, 1026 Goals. Ctrl-click/middle = Goals, Shift-click/right = Statistics (the script gates these on global 439, set once the game is running). Hovering the top edge opens the bar; F-keys/Ctrl letters are the accelerators.
- Esc opens the modern host menu (never the game's bar). Meters are solid, draggable; arrows/A/D move 1% with acceleration while held.
- Online games: the game's own bar is off (its modal loop would consume logged input). Instead a host-only bar reads `Frontend::pollRaw` (not logged, not counted as a game poll), freezes the game clock, only runs on your own live turn, has no keyboard shortcuts and only enables About/Help/Volume/Statistics/Goals, which call host screens (`Graphics::barAction`). Middle mouse opens the stats screen directly. Rig test: `JBARHOST=1`.
- Notice cards: text from Display is baked into the screen and bg, but the card is repainted, so a TextLayer overlay redraws it (keeps the rent amount visible).

## Online chat
Enter opens a chat box (log above the input line), F2 shows the log, new messages toast along the bottom (clock = `ChatLog::nowMs`, a `needsRedraw` poll forces repaint), and the move recap lists what was said before each move. `engine/tools/chatlog.h` polls `GET /games/{id}/events?since=&wait=`; sending uses `POST /games/{id}/chat`. Chat is not part of the input log.

## Audio threading
`SoundSystem` shares mutex `_mu` with the audio thread: load files/soundfonts outside it or the game stalls (caused the end-of-turn hang).

## Test harness for online play (not in the repo)
Local server: `python3 server/jonesd.py --db x.sqlite --port 7791`. One Xvfb display per client (1600x1000), one `jones <cd> --scale 1 --no-crt` each with its own working folder and `jones.cfg` (`server=http://127.0.0.1:7791`, `netname`, `nettoken`, absolute `cd=`/`floppy=` paths), `SDL_AUDIODRIVER=dummy SDL_RENDER_DRIVER=software`, `JONES_PLAY_GID=n` to skip the lobby. Keys via xdotool: Esc, Down x4, Return (Online), Down x2, Return (My games), Return (game lobby). Game clicks map as x = 666 + 5*gx/6, y = 400 + gy on a 1600x1000 screen (window 320x240 at 640,380). A turn is used up by applying for a job repeatedly (Employment Office 98,160; Monolith 127,93; Cook 103,98; Done 226,157). Kill clients by pid of the game itself, never a wrapper shell: two clients on one display share input and look like a stall. Live chunks in `events` (kind `live`) can be decoded with `TurnPlay::decode`'s format to see exactly which clicks a client sent. The game runs near 45 to 60 polls per second, so waits are real minutes.

## Live relay and game end
- Game end: `winnerSeat()` (a player's `finStat` set) at the end of a play turn -> `final:true` upload; every client works it out on replay and shows the winner, then leaves. The first finisher ends the online game. The win ceremony (script 234) runs before finStat is set, so `TurnPlay::ceremony` detects 'all goals met and finStat 0' and keeps replay at normal speed with sound.
- Live relay: the active player's client posts `POST /games/{id}/live {base_seq,n,upto,log}` every ~18 polls (input events + pointer moves since the last chunk, same encoding as a turn); the server stores them as `live` events and deletes them when the turn is appended. Watchers' thread long-polls events and keeps chunks in order; the VM thread stops in the poll hook while `poll > upto`. When the `turn`/`done` event lands the stream is replaced by the recorded turn and checked (poll + digest) like a replay. Live games skip the move recap and fast-forward old turns.
- Mid-turn resume: the chunks of the turn in progress stay on the server (events kind `live`, any mode) until the turn is posted. Entering your own turn with chunks present replays them as input (turbo, muted) up to the last `upto` poll, then goes live with the chunk numbering continued. Quitting mid-turn drains the last chunk first; a crash loses at most ~0.3 s. After fast-forwarding a still screen the host must force a repaint (`Hooks.redraw` -> `needsRedraw`).

## Sending turn screen
See RESUME.md: SdlFrontend::sendingScreen shows the Socket City computer (built from view 708 loop 1 cel 8 in tools/skin.cpp) for at least 3 s while a turn uploads. Backdrop removal is a flood fill from the frame colour with tolerance 14 plus a fringe pass (tolerance 40); keep the full cel, cropping clips the keyboard.

## Pacing and logical size (2026-12-07 fixes)
- `SdlFrontend` pacing: `_start` (signed ms at game tick 0). `waitUntil` rebases when the game clock goes back (new game) or jumps > 600 ticks (restore); menus and `setTurbo(false)` resume from `_lastTicks`. The old `menu()` reset to "now" made the next Wait lie `ticks/60` s ahead.
- Host screens drawn at 640x480 (`menu`, `sendingScreen`, `prompt`, `pickAvatar`) must give back the caller's logical size (`restoreLogical`): the game maps clicks through it.
- Live watcher: `livePull` turns turbo on while the newest streamed poll is > 300 polls ahead, off again under 60.

## Open findings (play-phase tests, 2026-12-07)
- Win ceremony draws a light-blue block over the board's top-left (about game x 0..133, y 0..46), live and in replays.
- The ceremony loops until the winner clicks; other players see all of it at normal speed (Tab works only if they chose Watch).
- A take-a-turn player sitting on the waiting screen shows as AWAY in the lobby.
- "started the turn again" (watcher sent back to the menu) no longer fires in practice, since a reopened turn resumes its chunk numbering.

## Updates (OTA) and replay rules (2026-12-08)
- Version: `engine/src/version.h` (first updater release: 0.7.0 = build 700; 1.0 is kept for when the port is finished). `JONES_BUILD` = major*10000 + minor*100 + patch, only goes up. `JONES_REPLAY_REV` changes only when a change alters how a recorded online turn replays.
- **Replay rules (hard rule):** every client rebuilds an online game by replaying all its turns from the start, and updates are forced for online play, so a game started on an older version is finished on a newer one. The server stores each game's `replay_rev` (the creator's; matchmaking takes the lowest of the players) and the client sets `Vm::compatRev` from it. Any change to kernels, `Random`, timing/`Wait`, pacing that affects polls, the input tap, or the house rules in `rules.cpp` must bump `JONES_REPLAY_REV` and keep the old behaviour behind `if (vm.compatRev >= N)`. A client refuses a game whose rev is newer than its own (it says to update). Local games use the newest rules.
- Server: `GET /api/v1/version?platform=win64|linux64` (public) reads `releases/manifest.json` (next to the database, or `--releases DIR`); files are served from `releases/<build>/<platform>/<file>` by `GET /api/v1/updates/<build>/<platform>/<file>` with HTTP Range. Only files listed in the current release are served. Every signed-in call carries `X-Jones-Build`; below `min_online_build` the server answers 426 `update_required`.
- Client (`tools/updater.*`, `tools/update_ui.*`): background check at start; the offer is shown before the game if the answer comes within 2 s, else via Esc > Updates. Opening Online with a build below `min_online_build` shows "YOUR COPY IS OUT OF DATE" (Update now / What's in it / Play offline); a 426 while online does the same. Download: 256 KB Range parts into `update/<build>/`, resumable, SHA-256 checked (`src/sha256.*`, own code). Install: each file is moved to `<name>.old` and the new one moved in (rolled back on failure), notes saved to `update/notes.json`, then the program starts itself again with `--updated <old build>` (path taken at start, before the move) and shows What's new (the Jones Gazette). `*.old` files are deleted at the next start. `lastseen=` in jones.cfg shows What's new once for copies updated by hand. `--no-update` / `JONES_NO_UPDATE=1` turn it off.
- Server address: not in the source. `engine/server.url` (git-ignored, one line) is compiled in by CMake and `build-win.sh`; `server=` in jones.cfg and `JONES_SERVER` override it. Without either, online play says no server is set.
- Releasing: write `release-notes/<version>.txt` ("- " lines), bump `version.h`, then `tools/release.sh` (stages in `engine/release-out`), `--deploy` to publish (`engine/release.conf`, git-ignored, names the host and folder), `--force-online` to make online play require this build, `--linux` to add the Linux binary. The manifest goes up last, after its files.
- Released 0.7.0 (build 700) for win64 and linux64 on 2026-12-08; online play does not require it yet (`min_online_build` 0). Copies updated by hand to 0.7.0 show What's new once at their first start.
- Tested 2026-12-08 on Linux (Xvfb, local server): a build offered a fake newer one, downloaded, installed, restarted into the newer build and showed What's new; the out-of-date screen for online; a damaged file gives "COULD NOT UPDATE JONES" and changes nothing. Not yet: Windows rename + restart, a slow download (the progress screen).
- **Old games on a new version, verified 2026-12-08:** a real take-a-turn game (2 players, 13 turns, started on a build from before the updater) was opened by 0.7.0 against a copy of the server database: every turn replayed with matching poll counts and hashes and the client reached its own turn. Method: copy the DB, add a session for one seat, run a local server on it, start the client with `JONES_PLAY_GID=<id> JREPLAYLOG=1` (silent, Xvfb), choose Skip to my turn, and look for "your turn" and no "did not replay" in `jones.log`. Games made by the test bots hold fake states and cannot be replayed. Still to do: keep such a game's turns as golden test data and have `release.sh` refuse to publish when they stop replaying the same.
- Server updates keep games: games, turns and accounts live in the database, which a server update does not replace; schema changes only add columns (with defaults). A restart is a ~2 s gap; a turn sent in it gets the "Could not send your turn" retry and nothing is lost. A restart during a live game with watchers is not tested yet.

## MT-32 music (Munt)
With MT-32 ROM images present, the MT-32 choice plays through Munt's emulation of the module (libmt32emu 2.8.6, copied
into engine/third_party/mt32emu with a hand-written config.h). `src/mt32_synth.cpp` drives it as mt32.drv drives the
hardware:
- Start-up (driver function 1) uploads patch.001: display message 2 (`Jones-InThe-FastLane`), 48 patches to 05 00 00,
  the timbres to 08 2n 00 (14 common bytes, four 58-byte partials), after ABCD 48 more patches, after DCBA the 64
  rhythm keys to 03 01 10 and 9 bytes of partial reserve to 10 00 04, display message 1 (`Reality;WhatAConcept`),
  a fixed message to 52 00 0A, and master volume to 10 00 16 (the driver's 16-entry table; we send the top entry and
  let the mixer apply the game volume as for every output).
- patch.001 bytes 74-106 are three 11-entry reverb tables (mode, time, level). Reverb (function 11) sends that entry
  to 10 00 01 when it changes. Every MT-32 song in the game sets reverb 127 on the control channel, meaning "the
  global setting", which starts at 0 and is changed by DoSound 19.
- Controllers passed on: 1, 7, 10, 64, 123 only. Note-offs go out as velocity-0 note-ons. The driver reports 32 voices,
  so the interpreter shares channels out with controller 75; a sound's channel N plays on MIDI channel N, owned by the
  newest sound given voices on it, and a channel changing hands gets that sound's program, volume, pan, modulation,
  hold and bend.
ROM search: JONES_MT32_ROMS, the working folder, roms/, mt32-roms/, mt32/, the game folder and its roms/ and parent.
Original MT-32 control ROMs are preferred (1.07 first), then the CM-32L. Without ROMs the soundfont mapping is used.


- **Volume (fixed 2026-12-08)**: mt32.drv (and ScummVM) send each channel's volume times the master volume / 15; the
  game sets 12, so 127 goes out as 101. We used to send 127 and scale the mix afterwards, so Munt clipped (peak 32768):
  loud, distorted, quiet notes lost. `Synth::masterVolume` lets an output apply it (MT-32 does; the mixer then leaves
  music alone; speech is scaled separately). Checked against ScummVM's MIDI stream (`music_driver=alsa`,
  `alsa_port=14:0`, recorded with `aseqdump -p 14:0`): same notes, velocities and volumes. `JONES_MIDILOG=file` logs
  every message our MT-32 gets; Munt's dropped/cut-short notes are logged ("note dropped ... partials").
- The 52 00 0A message is six 0x16 bytes; the driver's seventh byte (0x20) is its checksum (harmless to Munt).
- **Lost notes (fixed 2026-12-08)**: messages must go through Munt's queue (`Synth::playMsg`), not `playMsgNow`. A
  note-on that needs partials held by a playing note starts that note's abort ramp; the queue keeps the new note and
  plays it when the ramp ends, while `playMsgNow` simply loses it. Busy passages (the title from about 11 s) dropped
  bass notes, crashes and chord notes, which also made chords sound out of tune. MIDI delay mode is IMMEDIATE (as
  ScummVM); the reverb change is queued too so it stays in order. Setup uploads stay immediate (nothing plays yet).
- **Timing**: when the game's clock drives the sequencer, its ticks arrive in bursts on the game thread. `TimedSynth`
  (audio.cpp) stamps every message with its tick and plays it at that tick's sample position, 2048 frames behind,
  with a slow drift correction and a re-anchor after a jump of more than a second. Before, messages took effect at the
  start of the next audio buffer (up to 23 ms off). `JONES_UNTIMED=1` restores the old path for comparison.
- **Program changes**: the module resets a part's pan to the new patch's own value, so the channel's pan is sent again
  right after; none is sent on the rhythm channel or when the part already has that patch (as mt32.drv and ScummVM).
- **Output mode**: COARSE (the module's 32 kHz output through its analogue filter, as ScummVM's built-in Munt 2.7.0);
  ACCURATE was about 6 dB brighter at 12-16 kHz. `JONES_MT32_ANALOG=0..3` overrides.
- How it was checked: ScummVM's MIDI to an external port (`aseqdump`, with arrival times) and its built-in path
  (`--dump-midi`) both match ours message for message; the module memory after setup is identical; per-second band
  levels of the title against ScummVM's built-in MT-32 recording are within about 1 dB (were up to 17 dB short).
  ScummVM's built-in path runs the music at about 57 ticks/s, 5% slower than the interpreter's 60; we keep 60.
- Debugging switches: `JONES_MIDILOG=file` (every message, with the frame it played at), `JONES_SYSEXLOG=file` (setup
  messages as hex lines), `JONES_AUDIOSTATS=1` (time to make each audio buffer, gaps between buffers).

## Picture transitions (replay rev 2)
The interpreter's DrawPic (kernel 8, 1788:00BB) draws into the bitmaps only, keeps the style (DS:090E; kept when not
given) and sets PicNotValid; Animate (1C6F:000A) then draws the cast and calls 19DB:001E, which sets the new palette
(except style 10) and runs a jump table on the style's low byte. Bit 15 of the style wipes to black first the mirror
way. Kernel table: DS:0B86 of scidhv.exe, 119 far pointers in vocab.999 order.
- 0: two 8-px columns from the centre out (black first: edges in); 1: the same with 5-px rows. 20 steps, untimed.
- 2 / 3: one 8-px column per timer tick from the right / left, 40 ticks (the only timed ones).
- 4 / 5: 5-px rows from the bottom / top, 40 steps, untimed.
- 6 / 7: a box closing from the edges / growing from the centre (8 px and 5 px per step), 20 steps, untimed.
- 8: 8x8 blocks in shift-register order (10 bits, taps 0x240, seed 0x4d2 & 0x240), untimed; 9: all at once.
- 10: palette fade out 100..0 and in 10..100 in steps of 10 (each palette load waits for retrace).
- 11-14: another routine (1439:159A), not used by Jones; shown at once here.
Jones: rooms default to 7 (gShowStyle), the board room 2, the notice room 1, the intro credits 2 and 3, restoring a
game 5. Our steps take one game tick each (2 rows per tick for 4/5, 64 blocks per tick for 8) and the game clock runs
on, as in the original, so music and input carry on; headless runs count the same ticks. Behind `compatRev >= 2`
(JONES_REPLAY_REV 2): older online games keep showing pictures at once. If a new picture is still waiting when the game
polls for input three times without an Animate, GetEvent runs the transition.

## Captions (CD speech as text)
The CD scripts only play speech (`proc0_18 N` -> DoAudio); the floppy printed the same lines from text resources 2xx,
and those texts are gone from the CD data. Captions come from `captions.txt` ("<clip>\t<text>\tbubble|box[\tas spoken]")
beside the program or in the CD folder, made by `engine/tools/make_captions.py` from a speech-to-text transcript of each
clip (faster-whisper) and the floppy texts: the floppy wording wins when it is close (>= 0.75 word similarity), and the
transcript is kept as the 4th column for the "as spoken" setting (`captionwords=floppy|spoken`). The per-building text
offsets between the two releases are not consistent, so matching is by content, not by number. captions.txt is game
text and stays out of the source tree.
- Drawn as the floppy drew them (`Graphics::drawBubble`): Print (Interface.sc) with gBubbleWindow (BubbleWindow, script
  113). Text in gUserFont (global 22), wrapped to 100 px, centred lines at (5,5) in a window 10 px larger; fill in
  global 512, text in 511 (or palFIND 164,59,59 / 248,236,156 when global 535 is set and 439 is not); view 0, loop
  global 513 (5-8, set by proc0_17 per building): corner cels 12-15, tail cel tNum-1, black edge lines; tail placement
  per tNum 1-12 relative to the tip (globals 440 tNum, 441/442 tip), as BubbleWindow.open. The CD scripts still set
  440-442 and call proc0_17 in every building. View 0's colours are matched to the nearest palette entries, so the
  game's palette and screen are never changed (overlay only).
- Tail only for clerk lines ("bubble" in the file) that were lip-synced to a talker (DoSync start with the clip number,
  `SoundSystem::talkerClip`); everything else is the same bubble centred in the 320x190 window area.
- `captionNow()` (tools/captions.h) builds the caption for the host and the rig (`JONES_CAPTIONS=1` on jonesctl).
- Floppy speech data with the CD's audio001.map present: `speechPlay` returns the clip's length and runs it silently on
  the game clock (lip sync, the script's wait and the caption as with sound; captions always on). Online games keep
  0.7.1's behaviour (length 0) so every client replays the same waits (`SoundSystem::silentLines`).

## Asset mixing (2026-12-08)
With the CD folder present the CD scripts always run (logic=1 whatever jones.cfg says); graphics, sound and speech data
switch per category. An asset change saves the game first (`restartKeepingGame`, at the next top-of-loop save point)
and restores it after the rebuild; a save that fails to load starts a fresh game. Floppy logic remains for floppy-only
installs: its board room (room1 init) calls Lock = kernel 122, so the kernel table runs on past DoSync with
AvoidPath, Sort, ATan, Lock (Lock is a no-op); a callk past the table throws with a backtrace.

## System kernels checked against the interpreters (2026-12-08)
- Every kernel both builds' scripts call is registered; the two kernel tables are identical except DoSound's subfunctions.
- **DoSound on floppy data**: SCIV256.EXE (1d35:022f) has the older 15-entry table: 0 volume, 1 sound on, 2 restore,
  3 voices, 4 update, 5 init, 6 dispose, 7 play (obj, bed), 8 stop, 9 pause, 10 fade, 11 cues, 12 send MIDI,
  13 reverb, 14 hold. `sound_kernels.cpp` maps these onto the CD numbers when the logic data has the 6/26 map. Before
  this the floppy scripts' init/play landed on suspend/dispose, so floppy music never started.
- **DoSound 3 (voices)** answers what each original driver's function 0 returns in CL: std.drv 1, tandy3v/ibmps1 3,
  adl/sndblast 9, cms 12, mt32 32 (`SoundSystem::polyphony`). The game pauses the music under speech on 1 voice
  (seen: PC speaker pauses for the employment clerk) and starts songs at number 100 on 3 or fewer (placeholder only).
- **DeviceInfo** (scidhv 1299:015c): 0 drive of a path ("X:" prefix or current), 1 current drive, 2 same device,
  3 floppy (A:/B:), 4 nothing, 5 save drive (we answer 0: none), 6 returns 1, 7/8 save file names (unused by Jones).
  Jones asks 0-3 only to prompt for a save disk on a floppy drive, which never happens here.
- Left as they are: MemoryInfo (only the debug showMem), Load/UnLoad/DisposeScript (resources load on demand),
  DoAudio 9/10 (audLANGUAGE, audCD: CD answers 1; audCD only in a debug path of Sync).
