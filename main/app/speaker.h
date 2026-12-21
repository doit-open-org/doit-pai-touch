#pragma once

#include <cstdint>

namespace speaker {
void Init();
void Begin();
void Report();
void Stop();
bool Busy();
void Receive(const uint8_t* data, int len, void*);
} // namespace speaker
