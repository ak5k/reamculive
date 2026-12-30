#include "midi_queue.h"

#include "midi_message.h"

#define SIZE_BYTES 2 // stored in front of each message

bool PushMidi(MidiQueue* queue, const unsigned char* message, int size)
{
    if (size < 1 || size > MIDI_MESSAGE_MAX_SIZE)
        return false;

    unsigned int position = queue->writePosition.load(std::memory_order_relaxed);
    unsigned int used = position - queue->readPosition.load(std::memory_order_acquire);
    if (used + SIZE_BYTES + size > MIDI_QUEUE_SIZE)
        return false;

    queue->bytes[position++ % MIDI_QUEUE_SIZE] = size & 0xff;
    queue->bytes[position++ % MIDI_QUEUE_SIZE] = size >> 8;
    for (int i = 0; i < size; i++)
        queue->bytes[position++ % MIDI_QUEUE_SIZE] = message[i];
    queue->writePosition.store(position, std::memory_order_release);
    return true;
}

int PopMidi(MidiQueue* queue, unsigned char* message)
{
    unsigned int position = queue->readPosition.load(std::memory_order_relaxed);
    if (position == queue->writePosition.load(std::memory_order_acquire))
        return 0;

    int size = queue->bytes[position++ % MIDI_QUEUE_SIZE];
    size |= queue->bytes[position++ % MIDI_QUEUE_SIZE] << 8;
    for (int i = 0; i < size; i++)
        message[i] = queue->bytes[position++ % MIDI_QUEUE_SIZE];
    queue->readPosition.store(position, std::memory_order_release);
    return size;
}
