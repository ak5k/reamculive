#include "midi_inbox.h"

#include <gtest/gtest.h>

#include <memory>

static std::unique_ptr<MidiInbox> MakeInbox(int messageCount)
{
    std::unique_ptr<MidiInbox> inbox(new MidiInbox());
    ClearInbox(inbox.get());
    for (int i = 0; i < messageCount; i++)
    {
        unsigned char bytes[] = {0x90, (unsigned char)(i / 128), (unsigned char)(i % 128)};
        AddToInbox(inbox.get(), bytes, 3, i);
    }
    return inbox;
}

TEST(MidiInbox, RemovingFromTheMiddleKeepsTheOrder)
{
    std::unique_ptr<MidiInbox> inbox = MakeInbox(4);
    RemoveFromInbox(inbox.get(), 1);
    ASSERT_EQ(3, inbox->count);
    EXPECT_EQ(0, GetFromInbox(inbox.get(), 0)->frameOffset);
    EXPECT_EQ(2, GetFromInbox(inbox.get(), 1)->frameOffset);
    EXPECT_EQ(3, GetFromInbox(inbox.get(), 2)->frameOffset);
}

TEST(MidiInbox, DropsTheOldestMessageWhenFull)
{
    std::unique_ptr<MidiInbox> inbox = MakeInbox(MIDI_INBOX_CAPACITY + 10);
    ASSERT_EQ(MIDI_INBOX_CAPACITY, inbox->count);
    for (int i = 0; i < inbox->count; i++)
    {
        ASSERT_EQ(i + 10, GetFromInbox(inbox.get(), i)->frameOffset);
    }
}

TEST(MidiInbox, StoresMessagesUpToTheLimitOnly)
{
    std::unique_ptr<MidiInbox> inbox = MakeInbox(0);
    unsigned char bytes[MIDI_MESSAGE_MAX_SIZE + 1] = {0xf0};
    bytes[MIDI_MESSAGE_MAX_SIZE - 1] = 0xf7;
    EXPECT_FALSE(AddToInbox(inbox.get(), bytes, MIDI_MESSAGE_MAX_SIZE + 1, 0));
    EXPECT_EQ(0, inbox->count);
    EXPECT_TRUE(AddToInbox(inbox.get(), bytes, MIDI_MESSAGE_MAX_SIZE, 0));
    EXPECT_EQ(0xf7, GetFromInbox(inbox.get(), 0)->bytes[MIDI_MESSAGE_MAX_SIZE - 1]);
}
