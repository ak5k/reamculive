#include "midi_message.h"

int GetMidiMessageSize(const unsigned char* bytes, int size)
{
    if (size < 1 || bytes[0] < 0x80)
    {
        return 0;
    }

    if (bytes[0] == 0xf0)
    {
        for (int i = 1; i < size; i++)
        {
            if (bytes[i] == 0xf7)
            {
                return i + 1;
            }
            if (bytes[i] >= 0x80)
            {
                return 0;
            }
        }
        return 0;
    }

    int needed = 3;
    if ((bytes[0] & 0xe0) == 0xc0 || bytes[0] == 0xf1 || bytes[0] == 0xf3)
    {
        needed = 2;
    }
    else if (bytes[0] >= 0xf4)
    {
        needed = 1;
    }
    if (size < needed)
    {
        return 0;
    }
    for (int i = 1; i < needed; i++)
    {
        if (bytes[i] >= 0x80)
        {
            return 0;
        }
    }
    return needed;
}
