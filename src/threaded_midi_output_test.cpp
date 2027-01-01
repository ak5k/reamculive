#include "testing/fake_reaper.h"
//
#include "threaded_midi_output.h"

#include <gtest/gtest.h>

#include <chrono>

#include <reaper_plugin_functions.h>

static std::unique_ptr<ThreadedMidiOutput> OpenOutput()
{
    ResetFakeReaper(0);
    return ThreadedMidiOutput::Create(CreateMIDIOutput(0, false, nullptr));
}

TEST(ThreadedMidiOutput, WithoutAnOutputThereIsNoThread)
{
    EXPECT_EQ(nullptr, ThreadedMidiOutput::Create(nullptr));
}

TEST(ThreadedMidiOutput, ClosingSendsItsMessagesInOrder)
{
    std::unique_ptr<ThreadedMidiOutput> output = OpenOutput();
    output->BeginClosing();
    const unsigned char sysex[] = {0xf0, 0x00, 0x66, 0x14, 0xf7};
    std::vector<Bytes> expected;
    for (int i = 0; i < 100; i++)
    {
        EXPECT_TRUE(output->Send(0x90, i, 0x7f));
        expected.push_back({0x90, (unsigned char)i, 0x7f});
    }
    EXPECT_TRUE(output->SendBytes(sysex, sizeof(sysex)));
    expected.push_back(Bytes(sysex, sysex + sizeof(sysex)));
    ThreadedMidiOutput::Close(std::move(output));

    EXPECT_EQ(expected, fakeReaper.wires[0]->messages);
    EXPECT_TRUE(fakeReaper.wires[0]->isClosed);
}

TEST(ThreadedMidiOutput, ClosingDropsWhatWasQueuedBefore)
{
    std::unique_ptr<ThreadedMidiOutput> output = OpenOutput();
    SetFakeWireStuck(0, true);
    output->Send(0x90, 0, 0x7f); // the thread may be sending this one already
    output->Send(0x90, 1, 0x7f);
    while (output->Send(0x90, 2, 0x7f)) // until the queue is full
    {
    }
    output->BeginClosing();
    EXPECT_TRUE(output->Send(0x90, 3, 0x7f));
    SetFakeWireStuck(0, false);
    ThreadedMidiOutput::Close(std::move(output));

    const std::vector<Bytes>& messages = fakeReaper.wires[0]->messages;
    ASSERT_FALSE(messages.empty());
    EXPECT_LE(messages.size(), 2u);
    EXPECT_EQ((Bytes{0x90, 3, 0x7f}), messages.back());
}

TEST(ThreadedMidiOutput, LeavesAGapBetweenSysexMessages)
{
    std::unique_ptr<ThreadedMidiOutput> output = OpenOutput();
    const unsigned char sysex[] = {0xf0, 0x00, 0x66, 0x14, 0xf7};
    output->BeginClosing();
    std::chrono::steady_clock::time_point start = std::chrono::steady_clock::now();
    for (int i = 0; i < 5; i++)
    {
        output->SendBytes(sysex, sizeof(sysex));
    }
    ThreadedMidiOutput::Close(std::move(output));
    std::chrono::duration<double> elapsed = std::chrono::steady_clock::now() - start;
    EXPECT_GE(elapsed.count(), 4 * 0.005);
}

TEST(ThreadedMidiOutput, ReportsMessagesThatAreTooLong)
{
    std::unique_ptr<ThreadedMidiOutput> output = OpenOutput();
    std::vector<unsigned char> message(5000, 0x11);
    EXPECT_FALSE(output->SendBytes(message.data(), (int)message.size()));
}
