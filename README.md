# JonesNet: Jones in the Fast Lane, standalone engine and online play

A clean-room SCI bytecode interpreter (C++17, SDL2, CMake) that runs Sierra's *Jones in the Fast Lane* natively on Windows and Linux, plus online multiplayer (**take-a-turn** and **live** games with accounts). No ScummVM, no DOS emulator. **This repository contains no game code or assets.**
You supply the data from your own copy of the game, from either build:

| Source | Needed |
|---|---|
| Floppy build | the `RESOURCE.*` files (and `*.DRV` are not needed) in one folder |
| CD build | the `RESOURCE.*` files plus, for speech, `audio001.map`/`audio001.002` and `cdaudio.map` |
| CD audio speech (optional) | the disc's `.cue` + `.bin` image (track 2 holds the red-book speech) |
| MT-32 music, emulated (optional) | your own Roland MT-32 ROM images (`MT32_CONTROL.ROM` and `MT32_PCM.ROM`, or MAME's `mt32_ctrl_1_07.rom` and `mt32_pcm.rom`) in a `roms` folder next to the executable or in the game folder, or set `JONES_MT32_ROMS`; played with Munt's emulator (LGPL 2.1, `engine/third_party/mt32emu`) |
| MT-32 / General MIDI music through a soundfont (optional) | any General MIDI soundfont (`FluidR3_GM.sf2`, MIT, works well); set `JONES_SF2` or put it next to the executable. Used for MT-32 when no ROM images are found |

Everything else (instrument banks, patch tables, scripts, graphics, sound data) is read from those files at run time.
The synthesizers (OPL2, SN76496-style, CMS-style, PC speaker) and the soundfont player ([TinySoundFont](https://github.com/schellingb/TinySoundFont), MIT, `engine/third_party/tsf.h`) are original or permissively licensed.


## Playing

`jones <game folder> [<second game folder>]`: give a floppy folder, a CD folder, or both (the build type is detected). With no arguments, folders named `jonescd` / `jonesfloppy` beside the program are used. Settings are saved to `jones.cfg`.

- **Mixing the builds**: with both folders the game runs the CD build's scripts, and graphics, sound data and speech data can each come from either build (Esc > Settings, or F5 to swap all three). Changing them restarts the game and carries on from a save made just before.
- **Captions** (Esc > Settings > Sound): the CD's spoken lines shown in the game's own speech bubble, the tail pointing at the clerk who speaks, in the floppy release's wording or as spoken on the CD. With floppy speech data the lines are silent and always captioned, as the floppy printed them. Captions need a `captions.txt` (clip number, text, style) beside the game; it is game dialogue and not included. `engine/tools/make_captions.py` builds one from your own copy (the floppy text resources and a speech-to-text run over the CD clips).
- **Music and speech output**: `--music KEY`, `--speech KEY` or the Sound settings (`jones <folder> --list-sound` lists the devices). MT-32 uses your ROM images if present, else a soundfont; if no soundfont is found, FluidR3_GM is downloaded once with `curl` (`--no-download` disables this).
- **Display**: `--scale N`; the settings set the scale (Auto or 2x-6x), pixel shape (TV 4:3 or square) and filter. The CRT filter is the author's own (`src/crt`).

Keys: Esc or F6 settings, F5 swap floppy/CD assets, F7 speech output, F8 music output, F9 display filter (Sharp, CRT, CRT strong), F11 fullscreen. Menu bar: move the mouse to the top edge (the original game menu; online games show About, Help, Volume, Statistics and Goals). Middle mouse button opens the Goals screen (Statistics online), right click the Statistics screen. Online: Enter chat, F2 chat log, F1 or middle mouse goals and statistics, Tab skip the move being watched.

## Online play

Open the settings menu (Esc), then **Online**.

- **Accounts** are created in the game (name + password; the server stores only a scrypt hash). Your login is remembered in `jones.cfg`.
- **Host / join / quick match** from the same menu; each game has a lobby with chat.
- **Take-a-turn**: play whenever you like. A game is one deterministic timeline: it starts from a fresh game seeded from the game id, and each turn is the list of inputs the active player gave the game. When your turn ends, your inputs are uploaded. When you open the game, your client replays the other players' turns (you watch what they did, with idle time skipped, then play your own). A state check at every turn end detects out-of-step games.
- **Chat**: press Enter in a game to write a message, F2 shows the chat log; messages also appear on the move recap.
- **Live**: lobby, ready-up and a handshake-protected relay. The other players follow your turn as you play it (a late joiner fast-forwards to the live edge), and when the turn is posted their copy is checked against it.
- **Watching moves**: before each opponent's move you get a recap (their goals, job, wage, "1 of 2") with *Watch* or *Skip to my turn*; Tab skips the move being watched. *Watch the game from the start* (game lobby) replays every move, also of finished games.
- **Resuming**: quitting or crashing in the middle of your turn loses nothing; reopening the game replays what you did and continues from there.
- **Game end**: the first player to reach all four goals wins. The game's winner celebration is shown to everyone, and the game closes for all players.
- While your finished turn uploads, a short "Sending turn" screen is shown.
- **House rules (online only)**: goals are chosen in seat order, later players must use at least the first player's goal points, and earlier players' goals are shown as marks on the meters. Hot-seat games play exactly like the original.
- Everyone in a game must run the same game scripts: the CD build's whenever its files are there (graphics, sound and speech can still differ per player).
- No server address is in the source. A build takes it from `engine/server.url` (one line, not in git); a player can set `server=` in `jones.cfg` or `JONES_SERVER` in the environment.
- **Updates**: the game checks for a new version at start and in Esc > Updates, downloads it (resumable, SHA-256 checked), installs it, restarts and shows what changed. Online play needs the newest version; games already going carry on after an update by the rules they started with. `--no-update` turns this off.

How the replay works, determinism notes and the turn boundary (global 302 = active player) are in `NOTES.md`. The server is a separate small Python service and is not part of this repository.

## Building

```
cmake -S engine -B engine/build && cmake --build engine/build     # needs SDL2 and a C++17 compiler
engine/build/jones <game folder>                                    # also: jonesctl (scripted test rig), resdump, disasm, ...
engine/tools/build-win.sh                                           # Windows build with mingw-w64
```

`-DJONES_TEST_BUILD=ON` (the default for developer builds) adds F10: record gameplay to `recordings/` for replay in the headless rig (`engine/tools/rig.sh`). Turn it off for release builds.

## Layout

| Path | What |
|---|---|
| `engine/src` | interpreter, graphics, sound, save states, online client |
| `engine/tools` | the `jones` program, test rig, asset tools, Windows build script |
| `engine/third_party` | Munt's MT-32 emulator (LGPL 2.1), TinySoundFont (MIT) |
| `NOTES.md` | findings and design notes |

## Other tools

Extract art: `assetexport <game folder> <out folder>` writes every background, sprite cel, font and palette as PNG (for personal use of your own copy).

## License

MIT (see `LICENSE`), except `engine/third_party` (each under its own license, included there). The game data you supply remains the property of its owners.
