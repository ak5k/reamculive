#include <WDL/wdltypes.h>
//
#include "threaded_midi_output.h"

#include "midi_message.h"

#include <chrono>
#include <string.h>
#include <vector>

#include <reaper_plugin.h>

#define SYSEX_GAP_MS 5

// A reset takes a few milliseconds, and turning off all lights about 0.2 seconds on
// a slow MIDI cable.
#define CLOSE_TIMEOUT_MS 500

// The outputs whose driver hangs. Never destroyed, as that would wait for the
// driver when REAPER quits.
// NOLINTNEXTLINE(bugprone-throwing-static-initialization): nothing works without memory
static std::vector<std::unique_ptr<ThreadedMidiOutput>>* leftOpen =
    new std::vector<std::unique_ptr<ThreadedMidiOutput>>();

std::unique_ptr<ThreadedMidiOutput> ThreadedMidiOutput::Create(midi_Output* output)
{
    if (!output)
    {
        return nullptr;
    }

    std::unique_ptr<ThreadedMidiOutput> result(new ThreadedMidiOutput());
    result->output = output;
    if (!CreateWakeSignal(&result->wake))
    {
        return nullptr;
    }
    result->sender = std::thread(&ThreadedMidiOutput::SendQueued, result.get());
    return result;
}

ThreadedMidiOutput::~ThreadedMidiOutput()
{
    if (sender.joinable())
    {
        FinishSending();
        sender.join();
        DestroyWakeSignal(&wake);
    }
    output->Destroy();
}

void ThreadedMidiOutput::BeginClosing()
{
    isClosing = true;
}

void ThreadedMidiOutput::FinishSending()
{
    isClosing = true;
    isLastRound = true;
    PostWakeSignal(&wake);
}

void ThreadedMidiOutput::Close(std::unique_ptr<ThreadedMidiOutput> closing)
{
    if (!closing)
    {
        return;
    }
    closing->FinishSending();
    if (!closing->WaitUntilFinished(CLOSE_TIMEOUT_MS))
    {
        leftOpen->push_back(std::move(closing));
    }
}

void ThreadedMidiOutput::CloseLeftOpen()
{
    for (int i = (int)leftOpen->size() - 1; i >= 0; i--)
    {
        if ((*leftOpen)[i]->WaitUntilFinished(0))
        {
            leftOpen->erase(leftOpen->begin() + i);
        }
    }
}

bool ThreadedMidiOutput::WaitUntilFinished(int timeoutMs)
{
    return isFinished.wait_for(std::chrono::milliseconds(timeoutMs)) == std::future_status::ready;
}

bool ThreadedMidiOutput::Send(int status, int data1, int data2)
{
    unsigned char message[3] = {(unsigned char)status, (unsigned char)data1, (unsigned char)data2};
    return SendBytes(message, 3);
}

bool ThreadedMidiOutput::SendBytes(const unsigned char* message, int size)
{
    if (!PushMidi(isClosing ? &closingQueue : &queue, message, size))
    {
        return false;
    }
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
        // Read before the queue is emptied: nothing is queued after the last round starts.
        bool isLast = isLastRound;

        int size = 0;
        while ((size = PopMidi(isClosing ? &closingQueue : &queue, message)) > 0)
        {
            bool isSysex = message[0] == 0xf0;
            if (isSysex || wasSysex)
            {
                std::this_thread::sleep_until(lastSent + std::chrono::milliseconds(SYSEX_GAP_MS));
            }
            buffer.event.frame_offset = 0;
            buffer.event.size = size;
            if (size > 3)
            {
                output->SendMsg(&buffer.event, -1);
            }
            else
            {
                output->Send(message[0], size > 1 ? message[1] : 0, size > 2 ? message[2] : 0, -1);
            }
            lastSent = Clock::now();
            wasSysex = isSysex;
        }

        if (isLast)
        {
            finished.set_value();
            return;
        }
    }
}
