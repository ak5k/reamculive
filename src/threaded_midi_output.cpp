#include <WDL/wdltypes.h>
//
#include "threaded_midi_output.h"

#include "midi_message.h"

#include <chrono>
#include <string.h>

#include <reaper_plugin.h>

#define SYSEX_GAP_MS 5

std::unique_ptr<ThreadedMidiOutput> ThreadedMidiOutput::Create(midi_Output* output)
{
    if (!output)
        return nullptr;

    std::unique_ptr<ThreadedMidiOutput> result(new ThreadedMidiOutput());
    result->output = output;
    if (!CreateWakeSignal(&result->wake))
        return nullptr;
    result->sender = std::thread(&ThreadedMidiOutput::SendQueued, result.get());
    return result;
}

ThreadedMidiOutput::~ThreadedMidiOutput()
{
    if (sender.joinable())
    {
        isClosing = true;
        PostWakeSignal(&wake);
        sender.join();
        DestroyWakeSignal(&wake);
    }
    output->Destroy();
}

bool ThreadedMidiOutput::Send(int status, int data1, int data2)
{
    unsigned char message[3] = {(unsigned char)status, (unsigned char)data1, (unsigned char)data2};
    return SendBytes(message, 3);
}

bool ThreadedMidiOutput::SendBytes(const unsigned char* message, int size)
{
    if (!PushMidi(&queue, message, size))
        return false;
    PostWakeSignal(&wake);
    return true;
}

bool ThreadedMidiOutput::HasRoom() const
{
    return GetMidiQueueRoom(&queue) >= MIDI_QUEUE_SIZE / 2;
}

void ThreadedMidiOutput::SendQueued()
{
    using Clock = std::chrono::steady_clock;

    struct
    {
        MIDI_event_t event;
        unsigned char rest[MIDI_MESSAGE_MAX_SIZE];
    } buffer = {};

    unsigned char* message = buffer.event.midi_message;
    bool wasSysex = false;
    Clock::time_point lastSent = Clock::now();

    while (true)
    {
        WaitWakeSignal(&wake);
        // Read before the queue is emptied: nothing is queued after closing starts.
        bool isLastRound = isClosing;

        int size = 0;
        while ((size = PopMidi(&queue, message)) > 0)
        {
            bool isSysex = message[0] == 0xf0;
            if (isSysex || wasSysex)
                std::this_thread::sleep_until(lastSent + std::chrono::milliseconds(SYSEX_GAP_MS));
            buffer.event.frame_offset = 0;
            buffer.event.size = size;
            if (size > 3)
                output->SendMsg(&buffer.event, -1);
            else
                output->Send(message[0], size > 1 ? message[1] : 0, size > 2 ? message[2] : 0, -1);
            lastSent = Clock::now();
            wasSysex = isSysex;
        }

        if (isLastRound)
            return;
    }
}
