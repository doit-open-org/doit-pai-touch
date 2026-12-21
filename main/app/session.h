#pragma once

#include "app/speaker.h"
#include "app/ui.h"
#include <mutex>

namespace chat {

// Transport callbacks, the touch screen and the chat task run concurrently.
// Publish each state and its UI update together. Never hold this lock for I/O.
class Session {
public:
    enum class Phase { Idle, Opening, Listening, Playing, Draining, Closing };

    Phase Current() {
        std::lock_guard guard(lock_);
        return phase_;
    }

    void Ready() {
        std::lock_guard guard(lock_);
        phase_ = Phase::Idle;
        ui::Show(ui::State::Ready);
    }

    void Open() {
        std::lock_guard guard(lock_);
        phase_ = Phase::Opening;
        ui::Show(ui::State::Opening);
    }

    bool Activate() {
        std::lock_guard guard(lock_);
        if (phase_ != Phase::Opening) return false; // Cancelled during the handshake.
        speaker::Begin();
        phase_ = Phase::Listening;
        return true;
    }

    void Listening() {
        std::lock_guard guard(lock_);
        if (phase_ == Phase::Listening) ui::Show(ui::State::Listening);
    }

    void Reply(const char* text = nullptr) {
        std::lock_guard guard(lock_);
        if (phase_ != Phase::Listening && phase_ != Phase::Playing &&
            phase_ != Phase::Draining) return;
        // A late sentence can update the caption, but must not undo a TTS stop.
        if (phase_ != Phase::Draining || !text) phase_ = Phase::Playing;
        ui::Show(ui::State::Speaking, text ? text : "");
    }

    void Transcript(const char* text) {
        std::lock_guard guard(lock_);
        if (phase_ == Phase::Listening) ui::Show(ui::State::Listening, text);
    }

    void Drain() {
        std::lock_guard guard(lock_);
        if (phase_ == Phase::Playing || phase_ == Phase::Listening) phase_ = Phase::Draining;
    }

    bool Interrupt() {
        std::lock_guard guard(lock_);
        if (phase_ != Phase::Playing && phase_ != Phase::Draining) return false;
        speaker::Stop();
        phase_ = Phase::Opening; // Re-enable playback only after abort succeeds.
        return true;
    }

    bool Resume() {
        std::lock_guard guard(lock_);
        if (phase_ != Phase::Draining) return false;
        phase_ = Phase::Listening;
        return true;
    }

    bool Close() {
        std::lock_guard guard(lock_);
        if (phase_ == Phase::Idle || phase_ == Phase::Closing) return false;
        phase_ = Phase::Closing;
        speaker::Stop();
        ui::Show(ui::State::Closing);
        return true;
    }

private:
    std::mutex lock_;
    Phase phase_ = Phase::Idle;
};

} // namespace chat
