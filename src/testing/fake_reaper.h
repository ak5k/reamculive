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

// Behaves as seen in REAPER 7.86.
struct FakeParameter
{
    std::string name;
    double value = 0.; // in the units of the plug-in
    double minimum = 0.;
    double maximum = 1.;
    double middle = 0.5;   // at the normalized value 0.5
    double step = 0.;      // as the plug-in reports it, or 0
    bool isToggle = false; // as the plug-in reports it
    double grid = 0.;      // to which the plug-in rounds the values it gets, or 0
    std::string unit;
    std::string (*format)(double value) = nullptr; // instead of two decimals and the unit
    bool isHeld = false;                           // automation has no effect until TrackFX_EndParamEdit()
    bool isStuck = false;                          // only TrackFX_SetEQParam() changes it, after it did so once
};

struct FakeEffect
{
    GUID guid = {};
    std::string identifier;            // fx_ident
    std::string name;                  // fx_name
    std::vector<std::string> searches; // the names that TrackFX_AddByName finds it with
    std::vector<FakeParameter> parameters;
    std::vector<int> bandTypes; // of ReaEQ, by BANDTYPE; each band has three parameters
    std::vector<bool> areBandsOn;
    bool hasHiddenChange = false; // of a setting of ReaEQ, which gets no undo step until a parameter is set
    int setCount = 0;             // of TrackFX_SetParam()
    bool isEnabled = true;
    bool isOffline = false;
    HWND window = nullptr; // floating
    bool isInOpenChain = false;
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
    std::vector<FakeEffect> effects;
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
    int project = 1;                          // the active one, which has the tracks; other projects have none
    int windowCount = 0;                      // effect windows opened so far
    std::vector<FakeEffect> installedEffects; // with the defaults of the user
    std::vector<FakeEffect> factoryEffects;   // where the factory preset is different
    int undoBlockDepth = 0;
    std::vector<std::string> undoPoints;
    double automationGain = 1.; // of the volumes that REAPER shows

    int busyPortCount = 0; // tries to open a MIDI port that fail
    int portTryCount = 0;
    std::map<int, std::unique_ptr<FakeWire>> wires; // by output device
    std::map<int, std::vector<Bytes>> pendingInput; // by input device
};

extern FakeReaper fakeReaper;

void ResetFakeReaper(int trackCount);
MediaTrack* GetFakeTrack(int index);

// Between 0 and 1, as the surface sees it
double GetNormalized(const FakeParameter& parameter);

// Calls a surface function the way the realtime sanitizer can check it.
void RunRealtime(IReaperControlSurface* surface);
