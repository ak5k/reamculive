#pragma once

#include "midi_queue.h"
#include "wake_signal.h"

#include <atomic>
#include <future>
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

    // Drops what is still queued, so that only what is sent from now on goes out
    // before the output closes. There is always room for a reset of the unit.
    void BeginClosing();

    // Sends the messages since BeginClosing(), then closes the output. Gives up on a
    // driver that hangs, and leaves the output open.
    static void Close(std::unique_ptr<ThreadedMidiOutput> closing);

    // Closes the outputs that Close() left open, if their driver has returned since.
    static void CloseLeftOpen();

    // Waits for the thread, without a limit.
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
    void FinishSending();
    bool WaitUntilFinished(int timeoutMs);

    midi_Output* output = nullptr;
    MidiQueue queue = {};
    MidiQueue closingQueue = {}; // since BeginClosing()
    WakeSignal wake = {};
    std::atomic<bool> isClosing{false};
    std::atomic<bool> isLastRound{false};
    std::promise<void> finished; // set by the thread when it has sent everything
    std::future<void> isFinished = finished.get_future();
    std::thread sender;
};
