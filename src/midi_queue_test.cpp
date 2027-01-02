#include "midi_message.h"
#include "midi_queue.h"

#include <gtest/gtest.h>

#include <memory>
#include <string.h>
#include <thread>

TEST(MidiQueue, ReturnsMessagesInOrder)
{
    std::unique_ptr<MidiQueue> queue(new MidiQueue());
    unsigned char first[] = {0x90, 0x10, 0x7f};
    unsigned char second[] = {0xf0, 0x00, 0x66, 0x14, 0xf7};
    EXPECT_TRUE(PushMidi(queue.get(), first, 3));
    EXPECT_TRUE(PushMidi(queue.get(), second, 5));

    unsigned char message[MIDI_MESSAGE_MAX_SIZE] = {};
    ASSERT_EQ(3, PopMidi(queue.get(), message));
    EXPECT_EQ(0, memcmp(first, message, 3));
    ASSERT_EQ(5, PopMidi(queue.get(), message));
    EXPECT_EQ(0, memcmp(second, message, 5));
    EXPECT_EQ(0, PopMidi(queue.get(), message));
}

TEST(MidiQueue, RejectsSizesOutsideTheLimits)
{
    std::unique_ptr<MidiQueue> queue(new MidiQueue());
    unsigned char message[MIDI_MESSAGE_MAX_SIZE + 1] = {};
    EXPECT_FALSE(PushMidi(queue.get(), message, 0));
    EXPECT_FALSE(PushMidi(queue.get(), message, MIDI_MESSAGE_MAX_SIZE + 1));
    EXPECT_TRUE(PushMidi(queue.get(), message, MIDI_MESSAGE_MAX_SIZE));
}

TEST(MidiQueue, RefusesNewMessagesWhenFullAndKeepsTheOldOnes)
{
    std::unique_ptr<MidiQueue> queue(new MidiQueue());
    unsigned char message[3] = {0x90, 0, 0};
    int pushed = 0;
    while (PushMidi(queue.get(), message, 3))
    {
        pushed++;
        message[1] = pushed % 128;
    }
    EXPECT_EQ(MIDI_QUEUE_SIZE / 5, pushed);

    unsigned char popped[MIDI_MESSAGE_MAX_SIZE] = {};
    for (int i = 0; i < pushed; i++)
    {
        ASSERT_EQ(3, PopMidi(queue.get(), popped));
        ASSERT_EQ(i % 128, popped[1]);
    }
    EXPECT_EQ(0, PopMidi(queue.get(), popped));
}

TEST(MidiQueue, AFullQueueOfTextsIsSentInAFewSeconds)
{
    // REAPER waits for it when it quits, with 5 ms between two texts.
    std::unique_ptr<MidiQueue> queue(new MidiQueue());
    unsigned char text[15] = {0xf0, 0x00, 0x00, 0x66, 0x14, 0x12}; // of one strip
    int count = 0;
    while (PushMidi(queue.get(), text, sizeof(text)))
    {
        count++;
    }
    EXPECT_LE(count * 0.005, 3.);
}

TEST(MidiQueue, KnowsWhetherThereIsRoom)
{
    std::unique_ptr<MidiQueue> queue(new MidiQueue());
    EXPECT_EQ(MIDI_QUEUE_SIZE, GetMidiQueueRoom(queue.get()));
    unsigned char message[3] = {0x90, 0, 0};
    PushMidi(queue.get(), message, 3);
    EXPECT_EQ(MIDI_QUEUE_SIZE - 5, GetMidiQueueRoom(queue.get()));
    PopMidi(queue.get(), message);
    EXPECT_EQ(MIDI_QUEUE_SIZE, GetMidiQueueRoom(queue.get()));
}

TEST(MidiQueue, HandsMessagesToAnotherThread)
{
    std::unique_ptr<MidiQueue> queue(new MidiQueue());
    int count = 100000; // wraps around the buffer several times
    std::thread producer(
        [&queue, count]
        {
            for (int i = 0; i < count; i++)
            {
                unsigned char message[7] = {0};
                int size = 4 + (i % 4);
                memcpy(message, &i, sizeof(i));
                while (!PushMidi(queue.get(), message, size))
                {
                    std::this_thread::yield();
                }
            }
        }
    );

    int mismatches = 0;
    for (int i = 0; i < count; i++)
    {
        unsigned char message[MIDI_MESSAGE_MAX_SIZE] = {};
        int size = 0;
        while ((size = PopMidi(queue.get(), message)) == 0)
        {
            std::this_thread::yield();
        }
        int value = 0;
        memcpy(&value, message, sizeof(value));
        if (value != i || size != 4 + (i % 4))
        {
            mismatches++;
        }
    }
    producer.join();
    EXPECT_EQ(0, mismatches);
}
