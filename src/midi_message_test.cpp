#include "midi_message.h"

#include <gtest/gtest.h>

#include <vector>

static int SizeOf(std::vector<unsigned char> bytes)
{
    return GetMidiMessageSize(bytes.data(), (int)bytes.size());
}

TEST(MidiMessage, ShortMessagesHaveTheSizeOfTheirStatus)
{
    EXPECT_EQ(3, SizeOf({0x90, 0x5e, 0x7f}));
    EXPECT_EQ(3, SizeOf({0xe8, 0x00, 0x40, 0x00}));
    EXPECT_EQ(2, SizeOf({0xc0, 0x05, 0x00}));
    EXPECT_EQ(2, SizeOf({0xd0, 0x1d}));
    EXPECT_EQ(1, SizeOf({0xf8}));
}

TEST(MidiMessage, SysexEndsAtF7)
{
    EXPECT_EQ(6, SizeOf({0xf0, 0x00, 0x00, 0x66, 0x14, 0xf7, 0x00}));
}

TEST(MidiMessage, IncompleteMessagesAreRejected)
{
    EXPECT_EQ(0, SizeOf({}));
    EXPECT_EQ(0, SizeOf({0x00, 0x90, 0x7f}));
    EXPECT_EQ(0, SizeOf({0x90, 0x5e}));
    EXPECT_EQ(0, SizeOf({0x90, 0x5e, 0x80}));
    EXPECT_EQ(0, SizeOf({0xf0, 0x00, 0x00}));
    EXPECT_EQ(0, SizeOf({0xf0, 0x00, 0x90, 0xf7}));
}
