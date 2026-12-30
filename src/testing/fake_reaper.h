#pragma once

#include <WDL/wdltypes.h>
//
#include <reaper_plugin.h>

#include <condition_variable>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

typedef std::vector<unsigned char> Bytes;

struct FakeSend
{
    MediaTrack* target;
    double volume;
    double pan;
    bool isMuted;
};

struct FakeTrack
{
    GUID guid;
    std::string name;
    double volume = 1.;
    double pan = 0.;
    double peak = 0.;
    bool isMuted = false;
    bool isSoloed = false;
    bool isSelected = false;
    std::vector<FakeSend> sends;
    int hardwareOutputCount = 0;
};

// What a surface sent to one MIDI output. Its thread writes, the test reads.
struct FakeWire
{
    std::mutex mutex;
    std::condition_variable changed;
    std::vector<Bytes> messages;
    bool isClosed = false;
};

struct FakeReaper
{
    double now = 1000.;
    FakeTrack master;
    std::vector<std::unique_ptr<FakeTrack>> tracks;
    std::vector<IReaperControlSurface*> surfaces; // told about track changes

    std::map<std::string, std::string> projectState;
    int projectStateWriteCount = 0;
    std::map<std::string, void*> registered;

    std::vector<int> commands;       // from Main_OnCommand
    std::vector<Bytes> actionEvents; // from kbd_OnMidiEvent
    int arrowCount = 0;
    int jogSteps = 0;
    int refreshCount = 0;
    int playState = 0;
    double automationGain = 1.; // of the volumes that REAPER shows

    std::map<int, std::unique_ptr<FakeWire>> wires; // by output device
    std::map<int, std::vector<Bytes>> pendingInput; // by input device
};

extern FakeReaper fakeReaper;

void ResetFakeReaper(int trackCount);
MediaTrack* GetFakeTrack(int index);

// Calls a surface function the way the realtime sanitizer can check it.
void RunRealtime(IReaperControlSurface* surface);
