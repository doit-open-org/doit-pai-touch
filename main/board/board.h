#pragma once

#include <cstddef>
#include <cstdint>

namespace pai {
// UI coordinates after the panel mount rotation.
constexpr int kWidth = 296;
constexpr int kHeight = 240;

void InitDisplay();

using WakeHandler = void (*)(const char* word);
void InitVoice(WakeHandler wake);
bool Ready();
void FirstWakeWord(char (&word)[32]);
void FlushMic();
int ReadMic(uint8_t* packet, size_t capacity);
bool WritePcm(const int16_t* pcm, size_t samples);
} // namespace pai
