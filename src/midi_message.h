#pragma once

// The longest message that the MIDI queues carry, SysEx included
#define MIDI_MESSAGE_MAX_SIZE 1024

// Size of the first message in bytes, or 0 when it is not a complete message.
int GetMidiMessageSize(const unsigned char* bytes, int size);
