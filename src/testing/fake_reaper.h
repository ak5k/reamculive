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
    std::string ident; // such as ":bypass", or empty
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
    std::string newName;               // that the user gave it, or empty
    std::vector<std::string> searches; // the names that TrackFX_AddByName finds it with
    std::vector<FakeParameter> parameters;
    std::vector<int> bandTypes; // of ReaEQ, by BANDTYPE; each band has three parameters
    std::vector<bool> areBandsOn;
    bool hasHiddenChange = false; // of a setting of ReaEQ, which gets no undo step until a parameter is set
    int setCount = 0;             // of TrackFX_SetParam()
    int touchedParameter = 0;     // the last one in this effect
    bool isEnabled = true;
    bool isOffline = false;
    HWND window = nullptr;      // floating
    bool isInOpenChain = false; // is the effect that the open chain window of its track shows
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

// The effect window that has the keyboard focus, or had it last
struct FakeFocus
{
    MediaTrack* track = nullptr;
    GUID guid = {};
    int item = -1;          // the item of the effect, or -1
    int special = 0;        // the number of an input effect or one in a container, instead of the GUID
    bool isInChain = false; // the chain window, and not the window of the effect
    bool isFocused = false; // false when, for example, the arrange view has the focus now
};

// REAPER's last-touched parameter. A change through the API counts too, but not
// automation, undo or a change by the effect that it doesn't report.
struct FakeTouch
{
    MediaTrack* track = nullptr;
    GUID guid = {};
    int item = -1;     // as in FakeFocus
    int special = 0;   // as in FakeFocus
    int parameter = 0; // counts from 0
};

// What a surface sent to one MIDI output. Its thread writes, the test reads.
struct FakeWire
{
    std::mutex mutex;
    std::condition_variable changed;
    std::vector<Bytes> messages;
    bool isClosed = false;
    bool isStuck = false; // the device takes nothing until this ends
};

// How often the extension has asked for something, as it does so all the time
struct FakeCalls
{
    int trackGuid;
    int effectGuid;
    int effectIdentifier;
    int focusedEffect;
    int touchedParameter;
    int readState; // of GetExtState
    int writeState;
};

struct FakeReaper
{
    FakeCalls calls = {};
    double now = 1000.;
    FakeTrack master;
    std::vector<std::unique_ptr<FakeTrack>> tracks;
    std::vector<IReaperControlSurface*> surfaces; // told about track changes

    std::map<std::string, std::string> projectState;
    int projectStateWriteCount = 0;
    std::map<std::string, std::string> state;      // from SetExtState, by section and key
    std::map<std::string, std::string> savedState; // the part of it in reaper-extstate.ini
    std::map<std::string, void*> registered;

    std::vector<int> commands;       // from Main_OnCommand
    void (*onCommand)() = nullptr;   // what a command does at once, also from kbd_OnMidiEvent
    std::vector<Bytes> actionEvents; // from kbd_OnMidiEvent
    int arrowCount = 0;
    int jogSteps = 0;
    int refreshCount = 0;
    int playState = 0;
    double position = 0.;         // of the cursor, in seconds
    double projectConfig[8] = {}; // by the offsets of the HostConfig
    int project = 1;              // the active one, which has the tracks; other projects have none
    int windowCount = 0;          // effect windows opened so far
    FakeFocus focus;
    FakeTouch touch;                          // in the project with the tracks
    bool hasChainSelection = true;            // the setting chain_sel, since REAPER 7.06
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

// Reads the saved state again, as REAPER does when it starts.
void RestartFakeReaper();

// What the user does with the mouse
void ClickFakeEffect(int track, int effect);        // in its own window, which opens when it is closed
void ClickFakeEffectInChain(int track, int effect); // in the chain window
void ClickFakeArrangeView();
void TouchFakeParameter(int track, int effect, int parameter);

void SetFakeWireStuck(int device, bool isStuck);

// Between 0 and 1, as the surface sees it
double GetNormalized(const FakeParameter& parameter);

// Calls a surface function the way the realtime sanitizer can check it.
void RunRealtime(IReaperControlSurface* surface);
