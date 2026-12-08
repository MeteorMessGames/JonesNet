// Loads the game's own art for the online screens: the board picture (pic 11) and the four characters (views 282, 286, 292, 296).
#pragma once
#include "resource.h"
#include "sdl_frontend.h"

namespace jones {
bool loadSkin(ResourceManager &rm, SdlFrontend &fe);
}
