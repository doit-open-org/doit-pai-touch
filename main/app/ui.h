#pragma once

namespace ui {
enum class State { Offline, Connecting, Activation, Ready, Opening, Listening, Speaking, Closing, Error };
void Init();
void Show(State state, const char* detail = "");
bool InSettings();
} // namespace ui
