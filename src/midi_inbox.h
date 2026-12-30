#pragma once

#include "midi_message.h"

#define MIDI_INBOX_CAPACITY 256

struct InboxMessage
{
    int size;
    int frameOffset;
    unsigned char bytes[MIDI_MESSAGE_MAX_SIZE];
};

// The latest received messages, for scripts to read. Never allocates, so a
// realtime callback can fill it.
struct MidiInbox
{
    InboxMessage messages[MIDI_INBOX_CAPACITY];
    // Every index of `messages` once: first the `count` stored messages from
    // oldest to newest, then the free ones.
    int order[MIDI_INBOX_CAPACITY];
    int count;
};

void ClearInbox(MidiInbox* inbox);

// Drops the oldest message when the inbox is full. Returns false for messages
// longer than MIDI_MESSAGE_MAX_SIZE, which are not stored.
bool AddToInbox(MidiInbox* inbox, const unsigned char* bytes, int size, int frameOffset);

// `index` 0 is the oldest message and has to be less than `count`.
const InboxMessage* GetFromInbox(const MidiInbox* inbox, int index);
void RemoveFromInbox(MidiInbox* inbox, int index);
