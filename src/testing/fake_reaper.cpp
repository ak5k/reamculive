#include "fake_reaper.h"

#include "csurf.h"

#include <algorithm>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define REAPERAPI_IMPLEMENT
#include <reaper_plugin_functions.h>

#if defined(__has_feature)
#if __has_feature(realtime_sanitizer)
#include <sanitizer/rtsan_interface.h>
#define ALLOW_BLOCKING __rtsan::ScopedDisabler allowBlocking;
#define REALTIME       [[clang::nonblocking]]
#endif
#endif
#ifndef ALLOW_BLOCKING
#define ALLOW_BLOCKING
#define REALTIME
#endif

FakeReaper fakeReaper;

// The realtime sanitizer checks our code, not the fakes.
template <auto function>
struct Unchecked;

template <typename Result, typename... Args, Result (*function)(Args...)>
struct Unchecked<function>
{
    static Result call(Args... args)
    {
        ALLOW_BLOCKING
        return function(args...);
    }
};

static FakeTrack* ToFake(MediaTrack* track)
{
    return (FakeTrack*)track;
}

struct FakeEventList : MIDI_eventlist
{
    std::vector<std::vector<int>> events;

    void AddItem(MIDI_event_t*) override
    {
    }

    MIDI_event_t* EnumItems(int* position) override
    {
        if (*position >= (int)events.size())
        {
            return nullptr;
        }
        return (MIDI_event_t*)events[(*position)++].data();
    }

    void DeleteItem(int) override
    {
    }

    int GetSize() override
    {
        return 0;
    }

    void Empty() override
    {
        events.clear();
    }
};

struct FakeInput : midi_Input
{
    int device = 0;
    FakeEventList list;

    void start() override
    {
    }

    void stop() override
    {
    }

    void SwapBufs(unsigned int) override
    {
        ALLOW_BLOCKING
        list.events.clear();
        for (const Bytes& bytes : fakeReaper.pendingInput[device])
        {
            // Sized to the message, so that a sanitizer sees reads past its end.
            std::vector<int> storage(2 + ((std::max(bytes.size(), (size_t)4) + 3) / 4));
            MIDI_event_t* event = (MIDI_event_t*)storage.data();
            event->frame_offset = 7;
            event->size = (int)bytes.size();
            memcpy(event->midi_message, bytes.data(), bytes.size());
            list.events.push_back(storage);
        }
        fakeReaper.pendingInput[device].clear();
    }

    MIDI_eventlist* GetReadBuf() override
    {
        return &list;
    }
};

struct FakeOutput : midi_Output
{
    FakeWire* wire = nullptr;

    ~FakeOutput() override
    {
        std::lock_guard<std::mutex> lock(wire->mutex);
        wire->isClosed = true;
    }

    void Add(const Bytes& bytes)
    {
        ALLOW_BLOCKING
        std::unique_lock<std::mutex> lock(wire->mutex);
        wire->changed.wait(lock, [this] { return !wire->isStuck; });
        wire->messages.push_back(bytes);
        wire->changed.notify_all();
    }

    void SendMsg(MIDI_event_t* msg, int) override
    {
        Add(Bytes(msg->midi_message, msg->midi_message + msg->size));
    }

    void Send(unsigned char status, unsigned char data1, unsigned char data2, int) override
    {
        Add({status, data1, data2});
    }
};

// Windows still holds a port for a while after it was closed.
static bool IsPortBusy()
{
    fakeReaper.portTryCount++;
    if (fakeReaper.busyPortCount == 0)
    {
        return false;
    }
    fakeReaper.busyPortCount--;
    return true;
}

static midi_Input* FakeCreateMIDIInput(int device)
{
    if (IsPortBusy())
    {
        return nullptr;
    }
    FakeInput* input = new FakeInput();
    input->device = device;
    return input;
}

static midi_Output* FakeCreateMIDIOutput(int device, bool, int*)
{
    if (IsPortBusy())
    {
        return nullptr;
    }
    FakeWire* wire = fakeReaper.wires[device].get();
    if (wire)
    {
        std::lock_guard<std::mutex> lock(wire->mutex);
        if (!wire->isClosed) // only one program can have a port open, and only once
        {
            return nullptr;
        }
    }
    FakeOutput* output = new FakeOutput();
    fakeReaper.wires[device].reset(new FakeWire());
    output->wire = fakeReaper.wires[device].get();
    return output;
}

static double FakeTimePrecise()
{
    return fakeReaper.now;
}

static MediaTrack* FakeGetMasterTrack(ReaProject*)
{
    return (MediaTrack*)&fakeReaper.master;
}

static int FakeGetNumTracks()
{
    return (int)fakeReaper.tracks.size();
}

static MediaTrack* FakeGetTrack(ReaProject*, int index)
{
    return (MediaTrack*)fakeReaper.tracks[index].get();
}

static GUID* FakeGetTrackGUID(MediaTrack* track)
{
    fakeReaper.calls.trackGuid++;
    return &ToFake(track)->guid;
}

static bool FakeGetTrackName(MediaTrack* track, char* name, int size)
{
    snprintf(name, size, "%s", ToFake(track)->name.c_str());
    return true;
}

static ReaProject* FakeEnumProjects(int, char*, int)
{
    return (ReaProject*)(uintptr_t)fakeReaper.project; // NOLINT(performance-no-int-to-ptr): only a handle
}

static bool FakeValidatePtr2(ReaProject* project, void* pointer, const char* type)
{
    if (!strcmp(type, "ReaProject*"))
    {
        return pointer != nullptr;
    }
    if ((uintptr_t)(project ? project : FakeEnumProjects(-1, nullptr, 0)) != 1)
    {
        return false; // has no tracks
    }
    if (pointer == &fakeReaper.master)
    {
        return true;
    }
    for (const std::unique_ptr<FakeTrack>& track : fakeReaper.tracks)
    {
        if (track.get() == pointer)
        {
            return true;
        }
    }
    return false;
}

static void FakeGuidToString(const GUID* guid, char* text)
{
    snprintf(text, 64, "{%lu}", (unsigned long)guid->Data1);
}

static void FakeStringToGuid(const char* text, GUID* guid)
{
    unsigned long value = 0;
    *guid = {};
    // NOLINTNEXTLINE(bugprone-unchecked-string-to-number-conversion): the tests use small numbers
    if (sscanf(text, "{%lu}", &value) == 1)
    {
        guid->Data1 = value;
    }
}

static int FakeGetProjExtState(ReaProject*, const char*, const char* key, char* value, int size)
{
    snprintf(value, size, "%s", fakeReaper.projectState[key].c_str());
    return (int)strlen(value);
}

static int FakeSetProjExtState(ReaProject*, const char*, const char* key, const char* value)
{
    fakeReaper.projectState[key] = value;
    fakeReaper.projectStateWriteCount++;
    return 1;
}

// REAPER doesn't distinguish A to Z from a to z in keys.
static std::string GetStateName(const char* section, const char* key)
{
    std::string name = std::string(section) + "\n" + key;
    for (char& c : name)
    {
        if (c >= 'A' && c <= 'Z')
        {
            c += 'a' - 'A';
        }
    }
    return name;
}

static const char* FakeGetExtState(const char* section, const char* key)
{
    fakeReaper.calls.readState++;
    std::map<std::string, std::string>::const_iterator found = fakeReaper.state.find(GetStateName(section, key));
    return found == fakeReaper.state.end() ? "" : found->second.c_str();
}

static void FakeSetExtState(const char* section, const char* key, const char* value, bool isSaved)
{
    fakeReaper.calls.writeState++;
    fakeReaper.state[GetStateName(section, key)] = value;
    if (isSaved)
    {
        fakeReaper.savedState[GetStateName(section, key)] = value;
    }
}

static void FakeDeleteExtState(const char* section, const char* key, bool isSaved)
{
    fakeReaper.calls.writeState++;
    fakeReaper.state.erase(GetStateName(section, key));
    if (isSaved)
    {
        fakeReaper.savedState.erase(GetStateName(section, key));
    }
}

static std::string Trim(const std::string& text)
{
    size_t first = text.find_first_not_of(" \t");
    size_t last = text.find_last_not_of(" \t");
    return first == std::string::npos ? "" : text.substr(first, last - first + 1);
}

// Some keys come back changed or not at all, as each entry is a line of an ini file.
void RestartFakeReaper()
{
    fakeReaper.state.clear();
    for (const std::pair<const std::string, std::string>& entry : fakeReaper.savedState)
    {
        size_t sectionSize = entry.first.find('\n');
        std::string section = entry.first.substr(0, sectionSize);
        std::string lines = entry.first.substr(sectionSize + 1) + "=" + entry.second;
        for (size_t end = 0; end != std::string::npos; lines.erase(0, end + 1))
        {
            end = lines.find('\n');
            std::string line = Trim(lines.substr(0, end));
            size_t keySize = line.find('=');
            if (keySize == std::string::npos || keySize == 0 || line[0] == ';' || line[0] == '[')
            {
                continue;
            }
            fakeReaper.state[section + "\n" + Trim(line.substr(0, keySize))] = Trim(line.substr(keySize + 1));
        }
    }
    fakeReaper.savedState = fakeReaper.state;
}

static MediaTrack* FakeTrackFromID(int index, bool)
{
    if (index == 0)
    {
        return (MediaTrack*)&fakeReaper.master;
    }
    if (index < 0 || index > (int)fakeReaper.tracks.size())
    {
        return nullptr;
    }
    return (MediaTrack*)fakeReaper.tracks[index - 1].get();
}

static int FakeTrackToID(MediaTrack* track, bool)
{
    if (ToFake(track) == &fakeReaper.master)
    {
        return 0;
    }
    for (int i = 0; i < (int)fakeReaper.tracks.size(); i++)
    {
        if (fakeReaper.tracks[i].get() == ToFake(track))
        {
            return i + 1;
        }
    }
    return -1;
}

static int FakeNumTracks(bool)
{
    return (int)fakeReaper.tracks.size();
}

static MediaTrack* FakeGetSelectedTrack(ReaProject*, int index)
{
    if (fakeReaper.project != 1)
    {
        return nullptr;
    }
    for (const std::unique_ptr<FakeTrack>& track : fakeReaper.tracks)
    {
        if (track->isSelected && index-- == 0)
        {
            return (MediaTrack*)track.get();
        }
    }
    return nullptr;
}

// The master track comes first.
static MediaTrack* FakeGetSelectedTrack2(ReaProject* project, int index, bool wantMaster)
{
    if (wantMaster && fakeReaper.master.isSelected && index-- == 0)
    {
        return (MediaTrack*)&fakeReaper.master;
    }
    return FakeGetSelectedTrack(project, index);
}

static void FakeSetOnlyTrackSelected(MediaTrack* track)
{
    fakeReaper.master.isSelected = ToFake(track) == &fakeReaper.master;
    for (const std::unique_ptr<FakeTrack>& other : fakeReaper.tracks)
    {
        other->isSelected = other.get() == ToFake(track);
    }
}

static bool FakeOnSelectedChange(MediaTrack* track, int selected)
{
    FakeTrack* fake = ToFake(track);
    fake->isSelected = selected < 0 ? !fake->isSelected : selected != 0;
    for (IReaperControlSurface* surface : fakeReaper.surfaces)
    {
        surface->SetSurfaceSelected(track, fake->isSelected);
        if (fake->isSelected)
        {
            surface->OnTrackSelection(track);
        }
    }
    return fake->isSelected;
}

static int FakeGetTrackNumSends(MediaTrack* track, int category)
{
    if (category > 0)
    {
        return ToFake(track)->hardwareOutputCount;
    }
    return category == 0 ? (int)ToFake(track)->sends.size() : 0;
}

static double FakeGetTrackSendInfo(MediaTrack* track, int category, int index, const char* name)
{
    if (category != 0 || index < 0 || index >= (int)ToFake(track)->sends.size())
    {
        return 0.;
    }
    const FakeSend& send = ToFake(track)->sends[index];
    if (!strcmp(name, "P_DESTTRACK"))
    {
        return (double)(uintptr_t)send.target;
    }
    if (!strcmp(name, "D_VOL"))
    {
        return send.volume;
    }
    if (!strcmp(name, "D_PAN"))
    {
        return send.pan;
    }
    return !strcmp(name, "B_MUTE") && send.isMuted;
}

static bool FakeGetTrackUIVolPan(MediaTrack* track, double* volume, double* pan)
{
    *volume = ToFake(track)->volume * fakeReaper.automationGain;
    *pan = ToFake(track)->pan;
    return true;
}

// The hardware outputs come first, as the SDK documents.
static bool FakeGetTrackSendUIVolPan(MediaTrack* track, int index, double* volume, double* pan)
{
    index -= ToFake(track)->hardwareOutputCount;
    if (index < 0) // a new hardware output
    {
        *volume = 1.;
        *pan = 0.;
        return true;
    }
    if (index >= (int)ToFake(track)->sends.size())
    {
        return false;
    }
    *volume = ToFake(track)->sends[index].volume * fakeReaper.automationGain;
    *pan = ToFake(track)->sends[index].pan;
    return true;
}

static bool FakeSetTrackSendInfo(MediaTrack* track, int category, int index, const char* name, double value)
{
    if (category != 0 || index < 0 || index >= (int)ToFake(track)->sends.size())
    {
        return false;
    }
    if (!strcmp(name, "B_MUTE"))
    {
        ToFake(track)->sends[index].isMuted = value != 0;
    }
    return true;
}

static int FakeCreateTrackSend(MediaTrack* track, MediaTrack* target)
{
    if (!target) // as the SDK documents
    {
        return ToFake(track)->hardwareOutputCount++;
    }
    ToFake(track)->sends.push_back({target, 1., 0., false});
    return (int)ToFake(track)->sends.size() - 1;
}

// The index counts the hardware outputs first, here and in Extended(), as seen
// in REAPER 7.86.
static double FakeOnSendVolumeChange(MediaTrack* track, int index, double value, bool isRelative)
{
    int sendIndex = index - ToFake(track)->hardwareOutputCount;
    if (sendIndex < 0)
    {
        return value; // changes a hardware output
    }
    FakeSend& send = ToFake(track)->sends[sendIndex];
    send.volume = isRelative ? send.volume + value : value;
    for (IReaperControlSurface* surface : fakeReaper.surfaces)
    {
        surface->Extended(CSURF_EXT_SETSENDVOLUME, track, &index, &send.volume);
    }
    return send.volume;
}

static double FakeOnSendPanChange(MediaTrack* track, int index, double value, bool isRelative)
{
    int sendIndex = index - ToFake(track)->hardwareOutputCount;
    if (sendIndex < 0)
    {
        return value;
    }
    FakeSend& send = ToFake(track)->sends[sendIndex];
    send.pan = isRelative ? send.pan + value : value;
    for (IReaperControlSurface* surface : fakeReaper.surfaces)
    {
        surface->Extended(CSURF_EXT_SETSENDPAN, track, &index, &send.pan);
    }
    return send.pan;
}

static double FakeOnVolumeChange(MediaTrack* track, double value, bool isRelative)
{
    double* volume = &ToFake(track)->volume;
    *volume = isRelative ? *volume + value : value;
    return *volume;
}

static double FakeOnPanChange(MediaTrack* track, double value, bool isRelative)
{
    double* pan = &ToFake(track)->pan;
    *pan = isRelative ? *pan + value : value;
    return *pan;
}

static bool FakeOnMuteChange(MediaTrack* track, int mute)
{
    bool* isMuted = &ToFake(track)->isMuted;
    *isMuted = mute < 0 ? !*isMuted : mute != 0;
    return *isMuted;
}

static bool FakeOnSoloChange(MediaTrack* track, int solo)
{
    bool* isSoloed = &ToFake(track)->isSoloed;
    *isSoloed = solo < 0 ? !*isSoloed : solo != 0;
    return *isSoloed;
}

static void FakeSoloAllTracks(int solo)
{
    for (const std::unique_ptr<FakeTrack>& track : fakeReaper.tracks)
    {
        track->isSoloed = solo != 0;
    }
}

static void FakeSetSurfaceVolume(MediaTrack* track, double volume, IReaperControlSurface* ignored)
{
    for (IReaperControlSurface* surface : fakeReaper.surfaces)
    {
        if (surface != ignored)
        {
            surface->SetSurfaceVolume(track, volume);
        }
    }
}

static void FakeSetSurfacePan(MediaTrack* track, double pan, IReaperControlSurface* ignored)
{
    for (IReaperControlSurface* surface : fakeReaper.surfaces)
    {
        if (surface != ignored)
        {
            surface->SetSurfacePan(track, pan);
        }
    }
}

static void FakeSetSurfaceMute(MediaTrack* track, bool mute, IReaperControlSurface* ignored)
{
    for (IReaperControlSurface* surface : fakeReaper.surfaces)
    {
        if (surface != ignored)
        {
            surface->SetSurfaceMute(track, mute);
        }
    }
}

static void FakeSetSurfaceSolo(MediaTrack* track, bool solo, IReaperControlSurface* ignored)
{
    for (IReaperControlSurface* surface : fakeReaper.surfaces)
    {
        if (surface != ignored)
        {
            surface->SetSurfaceSolo(track, solo);
        }
    }
}

static void FakeResetAllCachedVolPanStates()
{
    for (IReaperControlSurface* surface : fakeReaper.surfaces)
    {
        surface->ResetCachedVolPanStates();
    }
}

// Tells one thing at a time to all surfaces, as REAPER does.
static void FakeUpdateAllExternalSurfaces()
{
    fakeReaper.refreshCount++;
    std::vector<IReaperControlSurface*>& surfaces = fakeReaper.surfaces;
    for (IReaperControlSurface* surface : surfaces)
    {
        surface->SetTrackListChange();
    }
    for (int i = 0; i <= (int)fakeReaper.tracks.size(); i++)
    {
        MediaTrack* track = FakeTrackFromID(i, true);
        const FakeTrack* fake = ToFake(track);
        for (IReaperControlSurface* surface : surfaces)
        {
            surface->SetSurfaceVolume(track, fake->volume);
        }
        for (IReaperControlSurface* surface : surfaces)
        {
            surface->SetSurfacePan(track, fake->pan);
        }
        for (IReaperControlSurface* surface : surfaces)
        {
            surface->SetTrackTitle(track, fake->name.c_str());
        }
        for (IReaperControlSurface* surface : surfaces)
        {
            surface->SetSurfaceMute(track, fake->isMuted);
        }
        for (IReaperControlSurface* surface : surfaces)
        {
            surface->SetSurfaceSolo(track, fake->isSoloed);
        }
        for (IReaperControlSurface* surface : surfaces)
        {
            surface->SetSurfaceSelected(track, fake->isSelected);
        }
    }
}

// Effects

double GetNormalized(const FakeParameter& parameter)
{
    if (parameter.value < parameter.middle)
    {
        return (parameter.value - parameter.minimum) / (parameter.middle - parameter.minimum) * 0.5;
    }
    return 0.5 + ((parameter.value - parameter.middle) / (parameter.maximum - parameter.middle) * 0.5);
}

static void SetRaw(FakeParameter* parameter, double value)
{
    if (parameter->isStuck)
    {
        return;
    }
    if (parameter->grid > 0)
    {
        value = parameter->minimum + (floor(((value - parameter->minimum) / parameter->grid) + 0.5) * parameter->grid);
    }
    parameter->value = std::clamp(value, parameter->minimum, parameter->maximum);
}

static void SetNormalized(FakeParameter* parameter, double value)
{
    double middle = parameter->middle;
    if (value < 0.5)
    {
        SetRaw(parameter, parameter->minimum + (value * 2. * (middle - parameter->minimum)));
    }
    else
    {
        SetRaw(parameter, middle + ((value - 0.5) * 2. * (parameter->maximum - middle)));
    }
}

static FakeEffect* GetEffect(MediaTrack* track, int index)
{
    std::vector<FakeEffect>& effects = ToFake(track)->effects;
    return index >= 0 && index < (int)effects.size() ? &effects[index] : nullptr;
}

// Null also for an effect that is offline
static FakeParameter* GetParameter(MediaTrack* track, int index, int parameter)
{
    FakeEffect* effect = GetEffect(track, index);
    if (!effect || effect->isOffline || parameter < 0 || parameter >= (int)effect->parameters.size())
    {
        return nullptr;
    }
    return &effect->parameters[parameter];
}

static void Touch(MediaTrack* track, int index, int parameter)
{
    FakeEffect* effect = GetEffect(track, index);
    if (!effect)
    {
        return;
    }
    effect->touchedParameter = parameter;
    fakeReaper.touch = {track, effect->guid, -1, 0, parameter};
}

// ReaEQ takes the values of TrackFX_SetEQParam() over when its window closes.
static void CloseWindow(MediaTrack* track, int index)
{
    FakeEffect* effect = GetEffect(track, index);
    for (int i = 0; effect->window && i < (int)effect->parameters.size(); i++)
    {
        if (effect->parameters[i].isStuck)
        {
            Touch(track, index, i);
        }
    }
    effect->window = nullptr;
}

// Has none while the effect is offline.
static int FakeParameterFromIdent(MediaTrack* track, int index, const char* ident)
{
    const FakeEffect* effect = GetEffect(track, index);
    for (int i = 0; effect && !effect->isOffline && i < (int)effect->parameters.size(); i++)
    {
        if (effect->parameters[i].ident == ident)
        {
            return i;
        }
    }
    return -1;
}

// Not while the effect is offline
static void TouchBypass(MediaTrack* track, int index)
{
    int bypass = FakeParameterFromIdent(track, index, ":bypass");
    if (bypass >= 0)
    {
        Touch(track, index, bypass);
    }
}

static int FakeEffectCount(MediaTrack* track)
{
    return (int)ToFake(track)->effects.size();
}

static GUID* FakeEffectGuid(MediaTrack* track, int index)
{
    fakeReaper.calls.effectGuid++;
    FakeEffect* effect = GetEffect(track, index);
    return effect ? &effect->guid : nullptr;
}

static bool FakeEffectEnabled(MediaTrack* track, int index)
{
    return GetEffect(track, index) && GetEffect(track, index)->isEnabled;
}

static void FakeSetEffectEnabled(MediaTrack* track, int index, bool isEnabled)
{
    if (GetEffect(track, index))
    {
        GetEffect(track, index)->isEnabled = isEnabled;
    }
    TouchBypass(track, index);
}

static bool FakeEffectOffline(MediaTrack* track, int index)
{
    return GetEffect(track, index) && GetEffect(track, index)->isOffline;
}

static int FakeParameterCount(MediaTrack* track, int index)
{
    FakeEffect* effect = GetEffect(track, index);
    if (!effect)
    {
        return 0;
    }
    return effect->isOffline ? 3 : (int)effect->parameters.size(); // bypass, wet and delta
}

static bool FakeParameterName(MediaTrack* track, int index, int parameter, char* name, int size)
{
    if (FakeEffectOffline(track, index))
    {
        const char* names[] = {"Bypass", "Wet", "Delta"};
        snprintf(name, size, "%s", parameter < 3 ? names[parameter] : "");
        return parameter < 3;
    }
    FakeParameter* fake = GetParameter(track, index, parameter);
    snprintf(name, size, "%s", fake ? fake->name.c_str() : "");
    return fake != nullptr;
}

static bool FakeParameterText(MediaTrack* track, int index, int parameter, char* text, int size)
{
    FakeParameter* fake = GetParameter(track, index, parameter);
    text[0] = 0;
    if (fake && fake->format)
    {
        snprintf(text, size, "%s", fake->format(fake->value).c_str());
    }
    else if (fake)
    {
        snprintf(text, size, "%.2f%s", fake->value, fake->unit.c_str());
    }
    return fake != nullptr;
}

static double FakeParameterNormalized(MediaTrack* track, int index, int parameter)
{
    FakeEffect* effect = GetEffect(track, index);
    if (effect && effect->isOffline && parameter < 3)
    {
        return 0.;
    }
    FakeParameter* fake = GetParameter(track, index, parameter);
    return fake ? GetNormalized(*fake) : -1.;
}

static double
FakeParameterRange(MediaTrack* track, int index, int parameter, double* minimum, double* maximum, double* middle)
{
    FakeParameter* fake = GetParameter(track, index, parameter);
    if (!fake)
    {
        return -1.;
    }
    *minimum = fake->minimum;
    *maximum = fake->maximum;
    *middle = fake->middle;
    return fake->value;
}

static bool FakeParameterSteps(
    MediaTrack* track,
    int index,
    int parameter,
    double* step,
    double* smallStep,
    double* largeStep,
    bool* isToggle
)
{
    FakeParameter* fake = GetParameter(track, index, parameter);
    if (!fake || (fake->step == 0 && !fake->isToggle))
    {
        return false;
    }
    *step = fake->step;
    *smallStep = *largeStep = 0;
    *isToggle = fake->isToggle;
    return true;
}

static bool FakeSetParameterNormalized(MediaTrack* track, int index, int parameter, double value)
{
    if (FakeEffectOffline(track, index) && parameter == 0)
    {
        FakeSetEffectEnabled(track, index, value < 0.5);
    }
    FakeParameter* fake = GetParameter(track, index, parameter);
    if (!fake)
    {
        return false;
    }
    SetNormalized(fake, value);
    fake->isHeld = true;
    Touch(track, index, parameter);
    return true;
}

static bool FakeSetParameter(MediaTrack* track, int index, int parameter, double value)
{
    FakeParameter* fake = GetParameter(track, index, parameter);
    if (!fake)
    {
        return false;
    }
    SetRaw(fake, value);
    fake->isHeld = true;
    Touch(track, index, parameter);
    GetEffect(track, index)->setCount++;
    GetEffect(track, index)->hasHiddenChange = false;
    return true;
}

static bool FakeEndParameterEdit(MediaTrack* track, int index, int parameter)
{
    FakeParameter* fake = GetParameter(track, index, parameter);
    if (!fake)
    {
        return false;
    }
    fake->isHeld = false;
    Touch(track, index, parameter);
    return true;
}

static HWND FakeFloatingWindow(MediaTrack* track, int index)
{
    return GetEffect(track, index) ? GetEffect(track, index)->window : nullptr;
}

static bool FakeEffectOpen(MediaTrack* track, int index)
{
    FakeEffect* effect = GetEffect(track, index);
    return effect && (effect->window || effect->isInOpenChain);
}

// The effect that the chain window shows, or -1 when it is closed
static int FakeVisibleInChain(MediaTrack* track)
{
    for (int i = 0; i < FakeEffectCount(track); i++)
    {
        if (GetEffect(track, i)->isInOpenChain)
        {
            return i;
        }
    }
    return -1;
}

static void FocusWindow(MediaTrack* track, int index, bool isInChain)
{
    fakeReaper.focus = {track, GetEffect(track, index)->guid, -1, 0, isInChain, true};
}

static void FakeShowEffect(MediaTrack* track, int index, int flag)
{
    FakeEffect* effect = GetEffect(track, index);
    if (!effect)
    {
        return;
    }
    if (flag == 3 && !effect->window && !effect->isOffline)
    {
        effect->window = (HWND)(uintptr_t)++fakeReaper.windowCount; // NOLINT(performance-no-int-to-ptr): only a handle
        FocusWindow(track, index, false);
    }
    if (flag == 2)
    {
        CloseWindow(track, index);
    }
}

// The chain window doesn't get the focus, but a floating window of the effect does.
// When the chain window had it last, REAPER 7.86 has no focused effect after this.
static void SelectInChain(MediaTrack* track, int index)
{
    int last = FakeVisibleInChain(track);
    FakeEffect* effect = GetEffect(track, index);
    if (last < 0 || !effect)
    {
        return;
    }
    GetEffect(track, last)->isInOpenChain = false;
    effect->isInOpenChain = true;
    FakeFocus* focus = &fakeReaper.focus;
    if (effect->window)
    {
        FocusWindow(track, index, false);
    }
    else if (focus->isInChain && focus->track == track && focus->isFocused)
    {
        focus->guid = effect->guid;
    }
    else if (focus->isInChain && focus->track == track)
    {
        *focus = {};
    }
}

// Returns false when the window of the effect is closed, or is of another project.
static bool FindFocusedEffect(int* trackIndex, int* effectIndex)
{
    const FakeFocus& focus = fakeReaper.focus;
    if (!focus.track || !FakeValidatePtr2(nullptr, focus.track, "MediaTrack*"))
    {
        return false;
    }
    *trackIndex = FakeTrackToID(focus.track, false) - 1;
    *effectIndex = focus.special;
    if (focus.special || focus.item >= 0)
    {
        return true;
    }
    for (int i = 0; i < FakeEffectCount(focus.track); i++)
    {
        const FakeEffect* effect = GetEffect(focus.track, i);
        if (memcmp(&effect->guid, &focus.guid, sizeof(GUID)) != 0)
        {
            continue;
        }
        *effectIndex = i;
        return focus.isInChain ? effect->isInOpenChain : effect->window != nullptr;
    }
    return false;
}

// Returns false when the effect is gone, or is of another project.
static bool FindTouchedParameter(int* trackIndex, int* item, int* effectIndex, int* parameter)
{
    const FakeTouch& touch = fakeReaper.touch;
    if (!touch.track || !FakeValidatePtr2(nullptr, touch.track, "MediaTrack*"))
    {
        return false;
    }
    *trackIndex = FakeTrackToID(touch.track, false) - 1;
    *item = touch.item;
    *effectIndex = touch.special;
    *parameter = touch.parameter;
    if (touch.special || touch.item >= 0)
    {
        return true;
    }
    for (int i = 0; i < FakeEffectCount(touch.track); i++)
    {
        if (!memcmp(&GetEffect(touch.track, i)->guid, &touch.guid, sizeof(GUID)))
        {
            *effectIndex = i;
            return true;
        }
    }
    return false;
}

static bool FakeGetTouchedOrFocusedEffect(int mode, int* track, int* item, int* take, int* effect, int* state)
{
    if (mode == 0)
    {
        fakeReaper.calls.touchedParameter++;
        *take = -1;
        if (FindTouchedParameter(track, item, effect, state))
        {
            return true;
        }
        *track = *item = *effect = *state = -1;
        return false;
    }
    fakeReaper.calls.focusedEffect++;
    *item = fakeReaper.focus.item;
    *take = 0;
    *state = fakeReaper.focus.isFocused ? 0 : 1;
    if (FindFocusedEffect(track, effect))
    {
        return true;
    }
    *track = *item = *take = *effect = -1;
    return false;
}

// Counts the tracks from 1, and doesn't know containers.
static int FakeGetFocusedEffect2(int* track, int* item, int* effect)
{
    if (!FindFocusedEffect(track, effect) || (*effect & 0x2000000))
    {
        *track = *item = *effect = 0;
        return 0;
    }
    ++*track;
    *item = fakeReaper.focus.item;
    return (*item < 0 ? 1 : 2) | (fakeReaper.focus.isFocused ? 0 : 4);
}

static int FakeAddEffect(MediaTrack* track, const char* name, bool, int)
{
    for (const FakeEffect& installed : fakeReaper.installedEffects)
    {
        if (std::count(installed.searches.begin(), installed.searches.end(), name))
        {
            static int id = 1000;
            std::vector<FakeEffect>& effects = ToFake(track)->effects;
            effects.push_back(installed);
            effects.back().guid.Data1 = ++id;
            if (!fakeReaper.undoBlockDepth)
            {
                fakeReaper.undoPoints.push_back("Add FX");
            }
            return (int)effects.size() - 1;
        }
    }
    return -1;
}

static bool FakeDeleteEffect(MediaTrack* track, int index)
{
    if (!GetEffect(track, index))
    {
        return false;
    }
    ToFake(track)->effects.erase(ToFake(track)->effects.begin() + index);
    return true;
}

// Only the factory preset, which is number -2
static bool FakeSetPreset(MediaTrack* track, int index, int preset)
{
    FakeEffect* effect = GetEffect(track, index);
    if (!effect || preset != -2)
    {
        return false;
    }
    for (const FakeEffect& factory : fakeReaper.factoryEffects)
    {
        if (factory.identifier == effect->identifier)
        {
            effect->parameters = factory.parameters;
            effect->bandTypes = factory.bandTypes;
            effect->areBandsOn = factory.areBandsOn;
        }
    }
    Touch(track, index, effect->touchedParameter);
    return true;
}

static void FakeBeginUndoBlock(ReaProject*)
{
    fakeReaper.undoBlockDepth++;
}

// Without a flag for the effects, REAPER sees no change of them.
static void FakeEndUndoBlock(ReaProject*, const char* description, int flags)
{
    if (--fakeReaper.undoBlockDepth == 0 && (flags & UNDO_STATE_FX))
    {
        fakeReaper.undoPoints.push_back(description);
    }
}

// The band of a name such as BANDTYPE3, or -1
static int GetBandNumber(const FakeEffect* effect, const char* name, const char* prefix)
{
    size_t size = strlen(prefix);
    if (!effect || effect->isOffline || strncmp(name, prefix, size) != 0)
    {
        return -1;
    }
    int band = (int)strtol(name + size, nullptr, 10);
    return band < (int)effect->bandTypes.size() ? band : -1;
}

static bool FakeGetEffectConfig(MediaTrack* track, int index, const char* name, char* value, int size)
{
    fakeReaper.calls.effectIdentifier += !strcmp(name, "fx_ident");
    const FakeEffect* effect = GetEffect(track, index);
    int typeBand = GetBandNumber(effect, name, "BANDTYPE");
    int enabledBand = GetBandNumber(effect, name, "BANDENABLED");
    value[0] = 0;
    if (effect && !strcmp(name, "fx_ident")) // is empty while the effect is offline
    {
        snprintf(value, size, "%s", effect->isOffline ? "" : effect->identifier.c_str());
    }
    else if (effect && !strcmp(name, "fx_name"))
    {
        snprintf(value, size, "%s", effect->name.c_str());
    }
    else if (typeBand >= 0)
    {
        snprintf(value, size, "%d", effect->bandTypes[typeBand]);
    }
    else if (enabledBand >= 0)
    {
        snprintf(value, size, "%d", effect->areBandsOn[enabledBand] ? 1 : 0);
    }
    else
    {
        return false;
    }
    return true;
}

// Returns false also for the bands of ReaEQ, which it changes.
static bool FakeSetEffectConfig(MediaTrack* track, int index, const char* name, const char* value)
{
    if (!strcmp(name, "chain_sel"))
    {
        if (fakeReaper.hasChainSelection)
        {
            SelectInChain(track, (int)strtol(value, nullptr, 10));
        }
        return fakeReaper.hasChainSelection;
    }
    FakeEffect* effect = GetEffect(track, index);
    int typeBand = GetBandNumber(effect, name, "BANDTYPE");
    int enabledBand = GetBandNumber(effect, name, "BANDENABLED");
    if (typeBand >= 0 || enabledBand >= 0)
    {
        effect->hasHiddenChange = true;
    }
    if (typeBand >= 0)
    {
        effect->bandTypes[typeBand] = (int)strtol(value, nullptr, 10);
    }
    if (enabledBand >= 0)
    {
        effect->areBandsOn[enabledBand] = strtol(value, nullptr, 10) != 0;
    }
    return false;
}

// The band type of TrackFX_GetEQParam for the one of BANDTYPE
static int GetEqBandType(int bandType)
{
    const int types[] = {1, 4, 2, 5, 0, 2, 3, 6, 2, 2, 7};
    return types[bandType];
}

static bool FakeGetEqParameter(
    MediaTrack* track,
    int index,
    int parameter,
    int* bandType,
    int* bandIndex,
    int* parameterType,
    double* value
)
{
    const FakeEffect* effect = GetEffect(track, index);
    if (!effect || effect->isOffline || effect->bandTypes.empty())
    {
        return false;
    }
    int band = parameter / 3;
    *bandType = *parameterType = -1;
    *bandIndex = 0;
    *value = 0;
    if (band >= (int)effect->bandTypes.size())
    {
        return true;
    }
    *bandType = GetEqBandType(effect->bandTypes[band]);
    for (int i = 0; i < band; i++)
    {
        *bandIndex += GetEqBandType(effect->bandTypes[i]) == *bandType;
    }
    *parameterType = parameter % 3;
    *value = GetNormalized(effect->parameters[parameter]);
    return true;
}

// Adds bands of 1000 Hz after the others until there is the one that it changes.
// Another parameter type than 0 to 2 changes nothing. Values are normalized here.
static bool
FakeSetEqParameter(MediaTrack* track, int index, int bandType, int bandIndex, int parameterType, double value, bool)
{
    FakeEffect* effect = GetEffect(track, index);
    if (!effect || effect->isOffline || effect->bandTypes.empty() || bandType != 2)
    {
        return false;
    }
    int band = 0;
    for (;; band++)
    {
        if (band == (int)effect->bandTypes.size())
        {
            effect->hasHiddenChange = true;
            effect->bandTypes.push_back(8);
            effect->areBandsOn.push_back(true);
            const double values[] = {0.47604861855507, 0.25, 0.5}; // 1000 Hz, 0 dB and 2 octaves
            for (int i = 0; i < 3; i++)
            {
                FakeParameter added = effect->parameters[i];
                added.value = values[i];
                added.isHeld = added.isStuck = false;
                effect->parameters.insert(effect->parameters.begin() + band * 3 + i, added);
            }
        }
        if (GetEqBandType(effect->bandTypes[band]) == bandType && bandIndex-- == 0)
        {
            break;
        }
    }
    if (parameterType < 0 || parameterType > 2)
    {
        return true;
    }
    FakeParameter* parameter = &effect->parameters[(band * 3) + parameterType];
    parameter->isStuck = false;
    SetNormalized(parameter, value);
    parameter->isStuck = true;
    Touch(track, index, (band * 3) + parameterType);
    return true;
}

static bool FakeEffectName(MediaTrack* track, int index, char* name, int size)
{
    const FakeEffect* effect = GetEffect(track, index);
    if (!effect)
    {
        snprintf(name, size, "%s", "");
        return false;
    }
    snprintf(name, size, "%s", effect->newName.empty() ? effect->name.c_str() : effect->newName.c_str());
    return true;
}

static double FakeGetPeakInfo(MediaTrack* track, int)
{
    return ToFake(track)->peak;
}

// Not REAPER's curve: -60 dB to +12 dB in a straight line
static double FakeDB2SLIDER(double db)
{
    return std::clamp((db + 60.) / 72., 0., 1.) * 1000.;
}

static double FakeSLIDER2DB(double position)
{
    return (position / 1000. * 72.) - 60.;
}

static void FakeMain_OnCommand(int command, int)
{
    fakeReaper.commands.push_back(command);
    if (fakeReaper.onCommand)
    {
        fakeReaper.onCommand();
    }
}

static void FakeKbd_OnMidiEvent(MIDI_event_t* event, int)
{
    fakeReaper.actionEvents.push_back(Bytes(event->midi_message, event->midi_message + 3));
    if (fakeReaper.onCommand)
    {
        fakeReaper.onCommand();
    }
}

static void FakeOnArrow(int, bool)
{
    fakeReaper.arrowCount++;
}

static void FakeOnRewFwd(int, int steps)
{
    fakeReaper.jogSteps += steps;
}

static int FakeGetPlayState()
{
    return fakeReaper.playState;
}

static double FakeGetPosition()
{
    return fakeReaper.position;
}

// One measure takes two seconds.
static double FakeTimeToBeats(ReaProject*, double time, int* measures, int*, double*, int*)
{
    *measures = (int)floor(time / 2.);
    return (time * 2.) - (*measures * 4);
}

static void* FakeProjectConfigVarAddr(ReaProject*, int offset)
{
    return &fakeReaper.projectConfig[offset];
}

static int FakePlugin_register(const char* name, void* pointer)
{
    fakeReaper.registered[name] = pointer;
    return 1;
}

static bool FakeRealloc(char**, int*, int)
{
    return false;
}

static int FakeGetNumMIDIDevices()
{
    return 0;
}

// WDL dictates the names.
// NOLINTBEGIN(bugprone-reserved-identifier)
const char* __localizeFunc(const char* text, const char*, int)
{
    return text;
}

HWND __localizeDialog(HINSTANCE, const char*, HWND, DLGPROC, LPARAM, int)
{
    return nullptr;
}

// NOLINTEND(bugprone-reserved-identifier)

#define FAKE(name, function) ((name) = &Unchecked<&(function)>::call)

void ResetFakeReaper(int trackCount)
{
    fakeReaper = {};
    for (int i = 0; i < trackCount; i++)
    {
        std::unique_ptr<FakeTrack> track(new FakeTrack());
        track->guid = {};
        track->guid.Data1 = i + 1;
        track->name = "Track " + std::to_string(i + 1);
        fakeReaper.tracks.push_back(std::move(track));
    }
    fakeReaper.master.name = "MASTER";

    FAKE(CreateMIDIInput, FakeCreateMIDIInput);
    FAKE(CreateMIDIOutput, FakeCreateMIDIOutput);
    FAKE(time_precise, FakeTimePrecise);
    FAKE(GetMasterTrack, FakeGetMasterTrack);
    FAKE(GetNumTracks, FakeGetNumTracks);
    FAKE(GetTrack, FakeGetTrack);
    FAKE(GetTrackGUID, FakeGetTrackGUID);
    FAKE(GetTrackName, FakeGetTrackName);
    FAKE(EnumProjects, FakeEnumProjects);
    FAKE(ValidatePtr2, FakeValidatePtr2);
    FAKE(guidToString, FakeGuidToString);
    FAKE(stringToGuid, FakeStringToGuid);
    FAKE(GetProjExtState, FakeGetProjExtState);
    FAKE(SetProjExtState, FakeSetProjExtState);
    FAKE(GetExtState, FakeGetExtState);
    FAKE(SetExtState, FakeSetExtState);
    FAKE(DeleteExtState, FakeDeleteExtState);
    FAKE(CSurf_TrackFromID, FakeTrackFromID);
    FAKE(CSurf_TrackToID, FakeTrackToID);
    FAKE(CSurf_NumTracks, FakeNumTracks);
    FAKE(GetSelectedTrack, FakeGetSelectedTrack);
    FAKE(GetSelectedTrack2, FakeGetSelectedTrack2);
    FAKE(SetOnlyTrackSelected, FakeSetOnlyTrackSelected);
    FAKE(CSurf_OnSelectedChange, FakeOnSelectedChange);
    FAKE(GetTrackNumSends, FakeGetTrackNumSends);
    FAKE(GetTrackSendInfo_Value, FakeGetTrackSendInfo);
    FAKE(GetTrackUIVolPan, FakeGetTrackUIVolPan);
    FAKE(GetTrackSendUIVolPan, FakeGetTrackSendUIVolPan);
    FAKE(SetTrackSendInfo_Value, FakeSetTrackSendInfo);
    FAKE(CreateTrackSend, FakeCreateTrackSend);
    FAKE(CSurf_OnSendVolumeChange, FakeOnSendVolumeChange);
    FAKE(CSurf_OnSendPanChange, FakeOnSendPanChange);
    FAKE(CSurf_OnVolumeChange, FakeOnVolumeChange);
    FAKE(CSurf_OnPanChange, FakeOnPanChange);
    FAKE(CSurf_OnMuteChange, FakeOnMuteChange);
    FAKE(CSurf_OnSoloChange, FakeOnSoloChange);
    FAKE(SoloAllTracks, FakeSoloAllTracks);
    // These call the surfaces back, so the sanitizer keeps checking.
    CSurf_SetSurfaceVolume = FakeSetSurfaceVolume;
    CSurf_SetSurfacePan = FakeSetSurfacePan;
    CSurf_SetSurfaceMute = FakeSetSurfaceMute;
    CSurf_SetSurfaceSolo = FakeSetSurfaceSolo;
    CSurf_ResetAllCachedVolPanStates = FakeResetAllCachedVolPanStates;
    TrackList_UpdateAllExternalSurfaces = FakeUpdateAllExternalSurfaces;
    FAKE(TrackFX_GetCount, FakeEffectCount);
    FAKE(TrackFX_GetFXGUID, FakeEffectGuid);
    FAKE(TrackFX_GetEnabled, FakeEffectEnabled);
    FAKE(TrackFX_SetEnabled, FakeSetEffectEnabled);
    FAKE(TrackFX_GetOffline, FakeEffectOffline);
    FAKE(TrackFX_GetNumParams, FakeParameterCount);
    FAKE(TrackFX_GetParamName, FakeParameterName);
    FAKE(TrackFX_GetFormattedParamValue, FakeParameterText);
    FAKE(TrackFX_GetParamNormalized, FakeParameterNormalized);
    FAKE(TrackFX_GetParamFromIdent, FakeParameterFromIdent);
    FAKE(TrackFX_GetParamEx, FakeParameterRange);
    FAKE(TrackFX_GetParameterStepSizes, FakeParameterSteps);
    FAKE(TrackFX_SetParamNormalized, FakeSetParameterNormalized);
    FAKE(TrackFX_SetParam, FakeSetParameter);
    FAKE(TrackFX_EndParamEdit, FakeEndParameterEdit);
    FAKE(TrackFX_GetFloatingWindow, FakeFloatingWindow);
    FAKE(TrackFX_GetOpen, FakeEffectOpen);
    FAKE(TrackFX_Show, FakeShowEffect);
    FAKE(TrackFX_GetChainVisible, FakeVisibleInChain);
    FAKE(TrackFX_GetFXName, FakeEffectName);
    FAKE(GetTouchedOrFocusedFX, FakeGetTouchedOrFocusedEffect);
    FAKE(GetFocusedFX2, FakeGetFocusedEffect2);
    FAKE(TrackFX_AddByName, FakeAddEffect);
    FAKE(TrackFX_Delete, FakeDeleteEffect);
    FAKE(TrackFX_SetPresetByIndex, FakeSetPreset);
    FAKE(TrackFX_GetNamedConfigParm, FakeGetEffectConfig);
    FAKE(TrackFX_SetNamedConfigParm, FakeSetEffectConfig);
    FAKE(TrackFX_GetEQParam, FakeGetEqParameter);
    FAKE(TrackFX_SetEQParam, FakeSetEqParameter);
    FAKE(Undo_BeginBlock2, FakeBeginUndoBlock);
    FAKE(Undo_EndBlock2, FakeEndUndoBlock);
    FAKE(Track_GetPeakInfo, FakeGetPeakInfo);
    FAKE(DB2SLIDER, FakeDB2SLIDER);
    FAKE(SLIDER2DB, FakeSLIDER2DB);
    FAKE(Main_OnCommand, FakeMain_OnCommand);
    FAKE(kbd_OnMidiEvent, FakeKbd_OnMidiEvent);
    FAKE(CSurf_OnArrow, FakeOnArrow);
    FAKE(CSurf_OnRewFwd, FakeOnRewFwd);
    FAKE(GetPlayState, FakeGetPlayState);
    FAKE(GetPlayPosition, FakeGetPosition);
    FAKE(GetCursorPosition, FakeGetPosition);
    FAKE(TimeMap2_timeToBeats, FakeTimeToBeats);
    FAKE(projectconfig_var_addr, FakeProjectConfigVarAddr);
    FAKE(plugin_register, FakePlugin_register);
    FAKE(realloc_cmd_ptr, FakeRealloc);
    FAKE(GetNumMIDIInputs, FakeGetNumMIDIDevices);
    FAKE(GetNumMIDIOutputs, FakeGetNumMIDIDevices);

    static int surfaceRate = 30;
    ReaMCULive::g_host_config = {&surfaceRate, 1, 2, 3, 4, 5};
    ReaMCULive::RegisterAPI();
}

MediaTrack* GetFakeTrack(int index)
{
    return (MediaTrack*)fakeReaper.tracks[index].get();
}

void ClickFakeEffect(int track, int effect)
{
    FakeEffect* clicked = &fakeReaper.tracks[track]->effects[effect];
    if (!clicked->window)
    {
        // NOLINTNEXTLINE(performance-no-int-to-ptr): only a handle
        clicked->window = (HWND)(uintptr_t)(1000 + (100 * track) + effect);
    }
    FocusWindow(GetFakeTrack(track), effect, false);
}

void ClickFakeEffectInChain(int track, int effect)
{
    std::vector<FakeEffect>& effects = fakeReaper.tracks[track]->effects;
    for (int i = 0; i < (int)effects.size(); i++)
    {
        effects[i].isInOpenChain = i == effect;
    }
    FocusWindow(GetFakeTrack(track), effect, true);
}

void ClickFakeArrangeView()
{
    fakeReaper.focus.isFocused = false;
}

void TouchFakeParameter(int track, int effect, int parameter)
{
    Touch(GetFakeTrack(track), effect, parameter);
}

void SetFakeWireStuck(int device, bool isStuck)
{
    FakeWire* wire = fakeReaper.wires[device].get();
    std::lock_guard<std::mutex> lock(wire->mutex);
    wire->isStuck = isStuck;
    wire->changed.notify_all();
}

static void CallRun(IReaperControlSurface* surface) noexcept REALTIME
{
    surface->Run();
}

void RunRealtime(IReaperControlSurface* surface)
{
    CallRun(surface);
}
