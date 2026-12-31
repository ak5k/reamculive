#pragma once

#include "midi_queue.h"
#include "wake_signal.h"

#include <atomic>
#include <memory>
#include <thread>

class midi_Output;

// Sends MIDI from its own thread, so that the callbacks which queue it never
// wait. Mackie units lose data that follows a SysEx message too closely, so the
// thread leaves a gap around those.
//
// Only one thread may call the functions. REAPER calls the surfaces and the
// ReaScript functions from its main thread.
class ThreadedMidiOutput
{
public:
    // Takes ownership of `output`. Returns null when `output` is null or the
    // thread can't be set up.
    static std::unique_ptr<ThreadedMidiOutput> Create(midi_Output* output);

    // Sends what is still queued, then closes the output.
    ~ThreadedMidiOutput();

    // Both return false when the message is dropped, because it is longer than
    // MIDI_MESSAGE_MAX_SIZE or the device is so far behind that the queue is
    // full.
    bool Send(int status, int data1, int data2);
    bool SendBytes(const unsigned char* message, int size);

    // Whether at least half of the queue is free, which is enough for everything
    // that a unit shows.
    bool HasRoom() const;

private:
    ThreadedMidiOutput() = default;
    void SendQueued();

    midi_Output* output = nullptr;
    MidiQueue queue = {};
    WakeSignal wake = {};
    std::atomic<bool> isClosing{false};
    std::thread sender;
};
