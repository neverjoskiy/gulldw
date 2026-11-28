// GullDW - PS4 Multi-Thread Downloader
// ui.hpp - SDL2 dark UI with DualShock 4 navigation
#pragma once
#include <time.h>

#include <string>

namespace dl {
class Downloader;
}

namespace ui {

struct Ctx {
    dl::Downloader* dl = nullptr;
    std::string ps4Ip;
    // The default thread count used when adding via the on-screen keyboard.
    int defaultThreads = 8;
};

// Runs the event/render loop until the user presses OPTIONS. Returns 0.
int run(const Ctx& ctx);

} // namespace ui
