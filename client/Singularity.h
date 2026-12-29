#pragma once
#include <functional>
#include <windows.h>

namespace chubby {
// Capture before the viewer closes, play after it lets go of the mouse.
std::function<void()> captureMirror(HWND viewer);
}
