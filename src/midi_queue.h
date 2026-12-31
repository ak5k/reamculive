#pragma once

#include <atomic>

// Has to be a power of two. Holds several refreshes of a whole unit. It is not
// larger, as a unit that is behind shows everything later by what is queued.
#define MIDI_QUEUE_SIZE 8192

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

// Returns the free bytes, of which a message takes two more than its size. Only for
// the thread that adds messages; the other one can free more at any time.
int GetMidiQueueRoom(const MidiQueue* queue);

// Copies the oldest message to `message`, which has room for
// MIDI_MESSAGE_MAX_SIZE bytes. Returns its size, or 0 when the queue is empty.
int PopMidi(MidiQueue* queue, unsigned char* message);
