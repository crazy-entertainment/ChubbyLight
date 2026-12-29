#pragma once

class QGuiApplication;

namespace chubby {
// Moonlight's main() prepares Qt, SDL and FFmpeg, and then leaves the rest to us.
int run(QGuiApplication &app);
}
