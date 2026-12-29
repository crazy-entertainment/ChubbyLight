#pragma once

#include "Common.h"
#include "Place.h"

class SdlInputHandler;
struct _VIDEO_STATS;
struct SDL_Surface;

namespace chubby {
bool reflecting();
// Moonlight calls these. Whether an event is already done with. Only the viewer in front drives its PC.
bool handled(const SDL_Event &event, SDL_Window *window, SdlInputHandler &input);
void opened(SDL_Window *window);
// What the last second was like, and what of it belongs on the picture.
void statistics(const _VIDEO_STATS &recent);
SDL_Surface *statisticsPicture();
// A viewer stays invisible until its first picture, and keeps the last one up while the launcher returns.
void reportFirstFrame();
void holdPicture(SDL_Window *window);
void connectionEnded(int error);
bool reportEmergencyStop();

int streamDesktop();
}
