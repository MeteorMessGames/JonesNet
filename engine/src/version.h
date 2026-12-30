// Version of this program. JONES_BUILD only ever goes up (update checks compare it); JONES_REPLAY_REV changes only
// when a change alters how a recorded online turn replays (see NOTES.md, "Replay rules"): older online games keep
// the rules they were started with.
#pragma once

#ifndef JONES_VERSION_MAJOR
#define JONES_VERSION_MAJOR 0
#endif
#ifndef JONES_VERSION_MINOR
#define JONES_VERSION_MINOR 7
#endif
#ifndef JONES_VERSION_PATCH
#define JONES_VERSION_PATCH 7
#endif
#ifndef JONES_VERSION_TWEAK
#define JONES_VERSION_TWEAK 7   // fourth part, 0-9 (0 = not shown: "0.7.7"); from 0.7.7.1 on, see JONES_BUILD
#endif
#define JONES_REPLAY_REV 8   // 2: DrawPic shows the picture at the next Animate with its transition (the clock runs on through it)
                             // 3: TextSize measures as the interpreter (192 when no width, a given width kept)
                             // 4: Format as the interpreter (%= centres, %s of a text resource number)
                             // 5: DisposeScript: the next load starts the script afresh, and it returns the value before it
                             // 6: as the CD interpreter: DoSound stop / dispose end the sound (signal -1, handle 0), pause
                             //    counts (two pauses need two resumes), Palette find-colour searches only the entries in use
                             //    by the sum of the colour differences, the last of equal ones winning
                             // 7: take-a-turn chess clock: a turn may take a forfeited player out (the game's Ctrl-Z let
                             //    through in it) and the turn order then skips that seat
                             // 8: the timeline's seed (Random and the start time) is the random one the server picked for the
                             //    game, not one made from the game id

#define JONES_STR2(x) #x
#define JONES_STR(x) JONES_STR2(x)
#if JONES_VERSION_TWEAK
#define JONES_VERSION JONES_STR(JONES_VERSION_MAJOR) "." JONES_STR(JONES_VERSION_MINOR) "." JONES_STR(JONES_VERSION_PATCH) "." JONES_STR(JONES_VERSION_TWEAK)
#else
#define JONES_VERSION JONES_STR(JONES_VERSION_MAJOR) "." JONES_STR(JONES_VERSION_MINOR) "." JONES_STR(JONES_VERSION_PATCH)
#endif
// Up to 0.7.6 the build was MAJOR*10000 + MINOR*100 + PATCH (0.7.6 = 706). Four-part versions from 0.7.7.1 on: the old
// number times ten plus the fourth part (0.7.7.1 = 7071, 0.7.8 = 7080), still above every earlier build.
#define JONES_BUILD ((JONES_VERSION_MAJOR * 10000 + JONES_VERSION_MINOR * 100 + JONES_VERSION_PATCH) * 10 + JONES_VERSION_TWEAK)

#ifdef _WIN32
#define JONES_PLATFORM "win64"
#else
#define JONES_PLATFORM "linux64"
#endif

// The multiplayer server. Not kept in the source: builds get it from engine/server.url (git-ignored) or
// -DJONES_DEFAULT_SERVER=...; jones.cfg (server=) and the JONES_SERVER environment variable override it.
#ifndef JONES_DEFAULT_SERVER
#define JONES_DEFAULT_SERVER ""
#endif
