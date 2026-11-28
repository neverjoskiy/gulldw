// GullDW - PS4 Multi-Thread Downloader
// ime_dialog.hpp - on-screen keyboard (sceImeDialog) wrapper
#pragma once
#include <time.h>

#include <string>

namespace ime {

enum class Poll { Idle, Running, Done, Cancelled, Error };

// Loads libSceImeDialog/libSceCommonDialog/libSceIme and initializes the
// common dialog system. Non-fatal if it fails (web UI stays usable).
bool init(std::string& errText);

// Opens the keyboard. Returns false if it cannot open (errText filled).
bool open(const std::string& title, const std::string& initialText, std::string& errText);

// Poll from the UI loop. Only meaningful when open() returned true.
Poll poll(std::string& result);

bool busy();

} // namespace ime
