#include "midi_inbox.h"

#include <string.h>

void ClearInbox(MidiInbox* inbox)
{
    inbox->count = 0;
    for (int i = 0; i < MIDI_INBOX_CAPACITY; i++)
    {
        inbox->order[i] = i;
    }
}

bool AddToInbox(MidiInbox* inbox, const unsigned char* bytes, int size, int frameOffset)
{
    if (size < 1 || size > MIDI_MESSAGE_MAX_SIZE)
    {
        return false;
    }
    if (inbox->count == MIDI_INBOX_CAPACITY)
    {
        RemoveFromInbox(inbox, 0);
    }

    InboxMessage* message = &inbox->messages[inbox->order[inbox->count++]];
    message->size = size;
    message->frameOffset = frameOffset;
    memcpy(message->bytes, bytes, size);
    return true;
}

const InboxMessage* GetFromInbox(const MidiInbox* inbox, int index)
{
    return &inbox->messages[inbox->order[index]];
}

void RemoveFromInbox(MidiInbox* inbox, int index)
{
    int freed = inbox->order[index];
    inbox->count--;
    for (int i = index; i < inbox->count; i++)
    {
        inbox->order[i] = inbox->order[i + 1];
    }
    inbox->order[inbox->count] = freed;
}
