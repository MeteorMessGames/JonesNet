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
#define JONES_VERSION_PATCH 4
#endif
#define JONES_REPLAY_REV 4   // 2: DrawPic shows the picture at the next Animate with its transition (the clock runs on through it)
                             // 3: TextSize measures as the interpreter (192 when no width, a given width kept)
                             // 4: Format as the interpreter (%= centres, %s of a text resource number)

#define JONES_STR2(x) #x
#define JONES_STR(x) JONES_STR2(x)
#define JONES_VERSION JONES_STR(JONES_VERSION_MAJOR) "." JONES_STR(JONES_VERSION_MINOR) "." JONES_STR(JONES_VERSION_PATCH)
#define JONES_BUILD (JONES_VERSION_MAJOR * 10000 + JONES_VERSION_MINOR * 100 + JONES_VERSION_PATCH)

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
