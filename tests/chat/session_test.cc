#include "app/session.h"
#include <cassert>
#include <cstdio>
#include <thread>

namespace {
ui::State shown;
bool playback;
using Phase = chat::Session::Phase;
}

void ui::Show(ui::State state, const char*) { shown = state; }
void speaker::Begin() { playback = true; }
void speaker::Stop() { playback = false; }

int main() {
    chat::Session session;
    auto listen = [&] {
        session.Open();
        assert(session.Activate());
        session.Listening();
        assert(playback && shown == ui::State::Listening);
    };
    auto late_events = [&] {
        session.Transcript("late STT");
        session.Reply();
        session.Reply("late TTS");
        session.Drain();
        session.Listening();
    };

    // End while listening. Late callbacks cannot revive a cancelled turn.
    session.Ready();
    listen();
    assert(session.Close());
    late_events();
    assert(!session.Close() && !session.Resume() && !session.Interrupt());
    assert(!playback && shown == ui::State::Closing);
    session.Ready();
    late_events();
    assert(shown == ui::State::Ready && session.Current() == Phase::Idle);

    // A later conversation can complete a reply and start another turn.
    listen();
    session.Reply();
    session.Reply("answer");
    assert(shown == ui::State::Speaking);
    session.Drain();
    session.Reply("last caption");
    assert(session.Resume());
    session.Listening();
    assert(shown == ui::State::Listening);
    session.Reply();
    assert(session.Interrupt());
    assert(session.Close() && !session.Activate());
    assert(!playback);

    // Cancelling during the hello handshake must not arm audio on completion.
    session.Ready();
    session.Open();
    assert(session.Close());
    assert(!session.Activate() && !playback);

    // Exercise the transport callback racing the touch task on either core.
    for (int i = 0; i < 100; ++i) {
        session.Ready();
        listen();
        std::thread callback(late_events);
        session.Close();
        session.Ready();
        callback.join();
        assert(!playback && shown == ui::State::Ready && session.Current() == Phase::Idle);
    }
    puts("Chat: end while listening, cancellation, late replies, restart and racing callbacks passed");
}
