#pragma once

#include <atomic>

// Has to be a power of two. Holds seconds of traffic at the speed of a MIDI
// cable.
#define MIDI_QUEUE_SIZE 65536

// Lock-free queue of MIDI messages from one thread to one other thread.
// Positions only grow and wrap around as unsigned integers.
struct MidiQueue
{
    unsigned char bytes[MIDI_QUEUE_SIZE];
    std::atomic<unsigned int> writePosition;
    std::atomic<unsigned int> readPosition;
};

// Copies the message into the queue. Returns false when it does not fit.
bool PushMidi(MidiQueue* queue, const unsigned char* message, int size);

// Copies the oldest message to `message`, which has room for
// MIDI_MESSAGE_MAX_SIZE bytes. Returns its size, or 0 when the queue is empty.
int PopMidi(MidiQueue* queue, unsigned char* message);
