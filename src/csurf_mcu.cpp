/*
** reaper_csurf
** MCU support
** Copyright (C) 2006-2008 Cockos Incorporated
** License: LGPL.
** Changed by ak5k since 2023, see NOTICE.
*/
#include "csurf.h"
#include "equalizer.h"
#include "midi_inbox.h"
#include "midi_message.h"
#include "parameter_mapping.h"
#include <reascript_vararg.h>
#include "resource.h"
#include "threaded_midi_output.h"

#include <algorithm>
#include <chrono>
#include <ctype.h>
#include <math.h>
#include <memory>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <thread>
#include <vector>

#include <reaper_plugin_functions.h>

#include <WDL/db2val.h>
#include <WDL/localize/localize.h>
#include <WDL/win32_utf8.h>

// Realtime rule: REAPER calls Run() from a timer, and the other surface
// functions while it handles changes. None of them may allocate, lock, or wait
// in our code. Constructors and destructors may.

#define SPLASH_MESSAGE "ak5k MCU Live"

#define STRIP_COUNT      8  // channel strips on one unit
#define MASTER_FADER     8  // index of the master fader
#define FADER_COUNT      16 // MIDI channels, of which an MCU uses 9
#define DEFAULT_SIZE     9
#define BUTTON_COUNT     256
#define MIDI_DATA_COUNT  128 // MIDI data bytes are 0 to 127
#define DISPLAY_ROW_SIZE 56
#define DISPLAY_SIZE     (2 * DISPLAY_ROW_SIZE)
#define STRIP_TEXT_SIZE  7
#define TEXT_SIZE        512
#define VALUE_TEXT_SIZE  EQ_TEXT_SIZE

#define FADER_MAX        16383.0
#define FADER_RESOLUTION 16 // units send the upper 10 of the 14 bits
// How near to its value a fader without a motor takes over: one of 128 steps
#define PICKUP_TOLERANCE 128

// Motors wait until a value has stopped changing for this long, so that they
// don't run all the time during automation. 0 turns the delay off.
#define MOTOR_DELAY_DEFAULT_MS 400
#define MOTOR_DELAY_MAX_MS     5000
// For this long after something is done on a unit, they don't wait.
#define MOTOR_FOLLOW_SECONDS 0.250
#define VU_BOTTOM            70  // dB below full scale
#define VU_MAX_LEVEL         12  // 14 turns the clip light on and 15 turns it off
#define VU_FALL_SECONDS      1.4 // for VU_BOTTOM; they claim 1.8 s

// Old configurations can also have 2 and 4 set, which mean nothing now.
#define CONFIG_FLAG_FADER_TOUCH_MODE 1
#define CONFIG_FLAG_MOTORS_OFF       8
#define CONFIG_FLAG_EFFECT_WINDOW    16
// The EQ to insert, from 0 for EQ_REAEQ
#define CONFIG_EQ_SHIFT 5
#define CONFIG_EQ_MASK  3
// Off, so that old configurations have it on
#define CONFIG_FLAG_FOLLOW_OFF 128

#define CONFIG_FLAG_LAST_TOUCHED 256

// Windows holds a MIDI port for about a second after it was closed, but a new
// setting makes REAPER open it again at once.
#define PORT_RELEASE_MS 3000
#define PORT_RETRY_MS   50

#define ACTION_MAX 256 // that buttons can ask for in one Run()

#define DOUBLE_CLICK_SECONDS         0.250
#define FAKE_TOUCH_SECONDS           3.0
#define ARROW_REPEAT_SECONDS         0.1
#define TIME_DISPLAY_REFRESH_SECONDS 2.0
// Eight changing values take a fifth of the speed of a MIDI cable.
#define VALUE_DISPLAY_SECONDS 0.2
// If user accidentally hits fader, we want to wait for user
// to stop moving fader and then reset it to it's orginal position
#define FADER_REPOS_SECONDS 0.250

// One step of a V-Pot, as a part of the range of a parameter
#define PARAMETER_STEP 0.005

// What the faders control. The bits of a mode mask are 1 << (mode - 1), and the
// buttons are 0x28 + mode - 1. Pan (3) has no mode.
enum
{
    MODE_TRACK = 1,
    MODE_SENDS = 2,
    MODE_PLUGIN = 4,
};

// What one fader or V-Pot controls
enum
{
    TARGET_NONE,
    TARGET_VOLUME,
    TARGET_PAN,
    TARGET_SEND_VOLUME,
    TARGET_SEND_PAN,
    TARGET_PARAMETER,
    TARGET_EQ,
};

// What the master fader controls
enum
{
    MASTER_NOTHING,
    MASTER_VOLUME, // or the pan, of the master track or the output track
    MASTER_PARAMETER,
};

namespace ReaMCULive
{

struct Target
{
    int type;
    MediaTrack* track;
    int send; // counted as the control surface functions do
    int effect;
    int parameter; // -1 for settings of an EQ that are not parameters
    EqControl eq;  // for TARGET_EQ
};

// The last change of a parameter with one fader or V-Pot. The values are
// normalized. Switches and stepped parameters don't keep the value they get, so
// both are here: a fader or V-Pot goes on from the value it wanted.
struct ParameterMove
{
    int parameter;
    double wanted;
    double result;
    bool isHeld; // until TrackFX_EndParamEdit()
};

// Where the effect that plug-in mode shows is now
struct EffectPlace
{
    int index;          // in the chain, or -1 when there is none
    int parameterCount; // 0 while the effect is offline
};

// What a button asks REAPER to do
struct ButtonAction
{
    int command; // or 0 to pass the button to the action list
    int button;
    int modifiers;
};

// The effect that has the focus in REAPER, or had it last while its window is open
struct FocusedEffect
{
    MediaTrack* track; // null when there is none
    GUID guid;
    bool isFocused; // and not, for example, the arrange view
};

// The parameter that REAPER calls last touched
struct TouchedParameter
{
    MediaTrack* track;   // null when there is none in the chain of a track
    ReaProject* project; // null when nothing was touched
    GUID guid;           // of the effect
    int parameter;
};

HostConfig g_host_config;
REAPER_PLUGIN_HINSTANCE g_hInst;

class CSurf_MCULive;
static std::vector<CSurf_MCULive*> g_mcu_list; // sorted by configured offset

static int g_allmcus_bank_offset = 0;
static int g_split_bank_offset = 0;
static int g_mode_is_global = 0; // mask for global modes
static int g_is_split = 0;
static int g_split_point_idx = 0; // surface split point device index

static FocusedEffect g_focus = {}; // as last seen

// REAPER counts most changes by a unit as a touch, before the call returns. A unit
// makes them only in Run() and when it is deleted, so another answer after that is its
// own. All this is kept up to date only while a master fader can control a parameter.
static bool g_is_reading_touch = false;
static TouchedParameter g_reported_touch = {}; // by REAPER, when the current Run() started
static TouchedParameter g_ignored_touch = {};  // doesn't count, as a unit made it or nobody knows who did
static TouchedParameter g_last_touch = {};     // by the user, in the effect that plug-in mode showed then

// Set to have the next Run() update all surfaces once, however many changes
// asked for it.
static bool g_is_refresh_needed = false;

// Until then the motors of all units move without a delay.
static double g_motors_follow_until = 0;

// When a surface last closed its MIDI ports
static double g_ports_closed_time = -PORT_RELEASE_MS / 1000.;

// The track that the master fader controls, or null for the master track
static MediaTrack* g_output_track = nullptr;

static bool IsOutputTrackName(const char* name)
{
    char text[TEXT_SIZE] = "";
    for (int i = 0; i < TEXT_SIZE - 1 && name[i]; i++)
    {
        text[i] = (char)tolower((unsigned char)name[i]);
    }
    return strstr(text, "mcu") && strstr(text, "live");
}

// Finds the track that was saved in the project, or else the first one with a
// matching name, which it then saves.
static void ResolveOutputTrack()
{
    char text[TEXT_SIZE] = "";
    GUID saved = {};
    GetProjExtState(0, "ak5k", "mculiveout", text, TEXT_SIZE);
    bool hasSaved = text[0] != 0;
    if (hasSaved)
    {
        stringToGuid(text, &saved);
    }

    g_output_track = nullptr;
    MediaTrack* named = nullptr;
    int count = GetNumTracks();
    for (int i = 0; i < count; i++)
    {
        MediaTrack* track = GetTrack(0, i);
        if (hasSaved && !memcmp(GetTrackGUID(track), &saved, sizeof(GUID)))
        {
            g_output_track = track;
            return;
        }
        if (!named && GetTrackName(track, text, TEXT_SIZE) && IsOutputTrackName(text))
        {
            named = track;
        }
    }

    if (named)
    {
        g_output_track = named;
        guidToString(GetTrackGUID(named), text);
        SetProjExtState(0, "ak5k", "mculiveout", text);
    }
}

static void ValidateOutputTrack()
{
    if (g_output_track && !ValidatePtr2(0, g_output_track, "MediaTrack*"))
    {
        ResolveOutputTrack();
    }
}

static MediaTrack* GetTrackFromID(int idx)
{
    if (idx == 0 && g_output_track)
    {
        return g_output_track;
    }
    return CSurf_TrackFromID(idx, true);
}

static double int14ToVol(int value)
{
    return DB2VAL(SLIDER2DB(value * 1000.0 / FADER_MAX));
}

static double int14ToPan(int value)
{
    return 1.0 - (value / (FADER_MAX * 0.5));
}

static int volToInt14(double vol)
{
    double d = DB2SLIDER(VAL2DB(vol)) * FADER_MAX / 1000.0;
    return (int)lround(std::min(std::max(d, 0.0), FADER_MAX));
}

static int panToInt14(double pan)
{
    double d = (1.0 - pan) * FADER_MAX * 0.5;
    return (int)lround(std::min(std::max(d, 0.0), FADER_MAX));
}

static int normalizedToInt14(double value)
{
    return (int)lround(std::min(std::max(value, 0.0), 1.0) * FADER_MAX);
}

static unsigned char volToChar(double vol)
{
    double d = DB2SLIDER(VAL2DB(vol)) * 127.0 / 1000.0;
    return (unsigned char)lround(std::min(std::max(d, 0.0), 127.0));
}

static unsigned char panToChar(double pan)
{
    return (unsigned char)lround(std::min(std::max((pan + 1.0) * 63.5, 0.0), 127.0));
}

static int dbToMeterLevel(double db)
{
    double level = (db + VU_BOTTOM) * VU_MAX_LEVEL / VU_BOTTOM;
    return (int)std::min(std::max(level, 0.0), (double)VU_MAX_LEVEL);
}

// Copies up to `size` characters and returns their number. Characters that the
// display doesn't have become question marks.
static int CopyDisplayText(char* out, const char* text, int size)
{
    int length = 0;
    for (; *text && length < size; text++)
    {
        unsigned char c = (unsigned char)*text;
        if ((c & 0xc0) == 0x80) // inside a UTF-8 character
        {
            continue;
        }
        out[length++] = c < 0x80 ? *text : '?';
    }
    return length;
}

static void FormatVolume(double volume, char text[VALUE_TEXT_SIZE])
{
    int tenths = (int)floor((VAL2DB(volume) * 10.) + 0.5);
    if (tenths <= -1500) // the lowest value of VAL2DB
    {
        snprintf(text, VALUE_TEXT_SIZE, "-inf");
    }
    else
    {
        snprintf(text, VALUE_TEXT_SIZE, "%s%d.%d", tenths < 0 ? "-" : "", abs(tenths) / 10, abs(tenths) % 10);
    }
}

static void FormatPan(double pan, char text[VALUE_TEXT_SIZE])
{
    int percent = (int)floor((fabs(pan) * 100.) + 0.5);
    if (percent == 0)
    {
        snprintf(text, VALUE_TEXT_SIZE, "C");
    }
    else
    {
        snprintf(text, VALUE_TEXT_SIZE, "%d%c", percent, pan < 0 ? 'L' : 'R');
    }
}

// Fits in a strip: 0.0 ^, -12.3^, -120 ^ or 123456^
static void AddPickupMark(char text[VALUE_TEXT_SIZE], char mark)
{
    int length = (int)strlen(text);
    if (length >= STRIP_TEXT_SIZE - 1 && strchr(text, '.'))
    {
        length = STRIP_TEXT_SIZE - 2;
        if (text[length - 1] == '.')
        {
            length--;
        }
    }
    if (length < STRIP_TEXT_SIZE - 2)
    {
        text[length++] = ' ';
    }
    text[length++] = mark;
    text[length] = 0;
}

static int GetSendIndex(MediaTrack* src, MediaTrack* dst)
{
    if (!dst)
    {
        return -1;
    }
    int count = GetTrackNumSends(src, 0);
    for (int i = 0; i < count; i++)
    {
        // NOLINTNEXTLINE(performance-no-int-to-ptr): REAPER returns the track as a number
        MediaTrack* target = (MediaTrack*)(uintptr_t)GetTrackSendInfo_Value(src, 0, i, "P_DESTTRACK");
        if (target == dst)
        {
            return i;
        }
    }
    return -1;
}

// The control surface and UI functions count the hardware outputs of the track
// before its sends.
static int GetSurfaceSendIndex(MediaTrack* src, int sendIndex)
{
    return GetTrackNumSends(src, 1) + sendIndex;
}

// `missing` is returned when there is no send to the selected track.
static double GetSendValue(MediaTrack* src, const char* name, double missing)
{
    int idx = GetSendIndex(src, GetSelectedTrack(0, 0));
    return idx < 0 ? missing : GetTrackSendInfo_Value(src, 0, idx, name);
}

// An effect that is offline has only a name: REAPER still counts its bypass, wet
// and delta, but gives no values.
static int GetParameterCount(MediaTrack* track, int effect)
{
    return TrackFX_GetOffline(track, effect) ? 0 : TrackFX_GetNumParams(track, effect);
}

// Removes the last word in brackets, such as "(Cockos)", when something is before it.
static void CutLastBrackets(char* name)
{
    char* bracket = strrchr(name, '(');
    if (bracket && bracket - name > 1 && bracket[-1] == ' ')
    {
        bracket[-1] = 0;
    }
}

// Gets "ReaComp" for "VST: ReaComp (Cockos)", or the name that the user gave it.
static void GetShortEffectName(MediaTrack* track, int effect, char name[TEXT_SIZE])
{
    char original[TEXT_SIZE] = "";
    TrackFX_GetFXName(track, effect, name, TEXT_SIZE);
    TrackFX_GetNamedConfigParm(track, effect, "fx_name", original, TEXT_SIZE);
    if (strcmp(name, original) != 0)
    {
        return;
    }
    if (strstr(name, " out)")) // the number of outputs, such as "(32 out)"
    {
        CutLastBrackets(name);
    }
    CutLastBrackets(name); // the maker
    const char* type = strstr(name, ": ");
    if (type)
    {
        memmove(name, type + 2, strlen(type + 2) + 1);
    }
}

// Returns the size of the words that all names start with, such as "Band 1 ",
// or 0 when all names fit in a strip. Blank strips have an empty name.
static int GetSharedWordsSize(const char names[STRIP_COUNT][TEXT_SIZE])
{
    bool areAllShort = true;
    int count = 0;
    const char* first = nullptr;
    for (int i = 0; i < STRIP_COUNT; i++)
    {
        if (!names[i][0])
        {
            continue;
        }
        areAllShort = areAllShort && strlen(names[i]) < STRIP_TEXT_SIZE;
        if (count++ == 0)
        {
            first = names[i];
        }
    }
    if (count < 2 || areAllShort)
    {
        return 0;
    }

    int size = 0;
    for (int i = 0; first[i]; i++)
    {
        for (int k = 0; k < STRIP_COUNT; k++)
        {
            if (names[k][0] && names[k][i] != first[i])
            {
                return size;
            }
        }
        if (first[i] == ' ')
        {
            size = i + 1;
        }
    }
    return size;
}

// Returns -1 when the track doesn't have the effect.
static int FindEffect(MediaTrack* track, const GUID* wanted)
{
    int count = TrackFX_GetCount(track);
    for (int i = 0; i < count; i++)
    {
        const GUID* guid = TrackFX_GetFXGUID(track, i);
        if (guid && !memcmp(guid, wanted, sizeof(GUID)))
        {
            return i;
        }
    }
    return -1;
}

// Returns -1 also when the track or its project is gone.
static int FindEffectInProject(ReaProject* project, MediaTrack* track, const GUID* wanted)
{
    if (!track || !ValidatePtr2(project, project, "ReaProject*") || !ValidatePtr2(project, track, "MediaTrack*"))
    {
        return -1;
    }
    return FindEffect(track, wanted);
}

// Returns the track of an effect in its chain, and null for effects on items, in
// containers or for the input. The tracks count from 0 for the master track.
static MediaTrack* FindEffectTrack(int trackId, int item, int effect, GUID* guid)
{
    MediaTrack* track = item < 0 ? CSurf_TrackFromID(trackId, false) : nullptr;
    // Effects for the input have 0x1000000 added to their number, and effects in
    // containers 0x2000000.
    if (!track || effect < 0 || effect >= TrackFX_GetCount(track))
    {
        return nullptr;
    }
    const GUID* found = TrackFX_GetFXGUID(track, effect);
    if (!found)
    {
        return nullptr;
    }
    *guid = *found;
    return track;
}

// Finds only effects in the chain of a track. GetTouchedOrFocusedFX() exists since
// REAPER 7 and replaces GetFocusedFX2(), which counts the tracks from 1.
static FocusedEffect GetFocusedEffect()
{
    int track = 0; // from 0 for the master track
    int item = -1;
    int take = -1;
    int effect = -1;
    bool isFocused = false;
    if (GetTouchedOrFocusedFX)
    {
        int state = 0;
        if (!GetTouchedOrFocusedFX(1, &track, &item, &take, &effect, &state))
        {
            return {};
        }
        track++;
        isFocused = !(state & 1);
    }
    else if (GetFocusedFX2)
    {
        int state = GetFocusedFX2(&track, &item, &effect);
        if (!(state & 1))
        {
            return {};
        }
        isFocused = !(state & 4);
    }

    FocusedEffect focused = {nullptr, {}, isFocused};
    focused.track = FindEffectTrack(track, item, effect, &focused.guid);
    return focused.track ? focused : FocusedEffect();
}

// Finds the same effects as GetFocusedEffect(). Each project has its own answer.
static TouchedParameter GetTouchedParameter()
{
    int track = 0; // from 0 for the first track
    int item = -1;
    int take = -1;
    int effect = -1;
    TouchedParameter touched = {};
    if (!GetTouchedOrFocusedFX || !GetTouchedOrFocusedFX(0, &track, &item, &take, &effect, &touched.parameter))
    {
        return {};
    }
    touched.track = FindEffectTrack(track + 1, item, effect, &touched.guid);
    touched.project = EnumProjects(-1, nullptr, 0);
    return touched;
}

static bool IsSameEffect(MediaTrack* trackA, const GUID* guidA, MediaTrack* trackB, const GUID* guidB)
{
    return trackA == trackB && !memcmp(guidA, guidB, sizeof(GUID));
}

static bool IsSameParameter(const TouchedParameter* a, const TouchedParameter* b)
{
    return a->parameter == b->parameter && IsSameEffect(a->track, &a->guid, b->track, &b->guid);
}

// REAPER calls the bypass touched after a click on it, and again after loading a preset.
// An effect that is offline doesn't tell which parameter it is.
static bool IsBypass(MediaTrack* track, int effect, int parameter)
{
    return TrackFX_GetParamFromIdent(track, effect, ":bypass") == parameter;
}

static bool IsPan(int targetType)
{
    return targetType == TARGET_PAN || targetType == TARGET_SEND_PAN;
}

static bool IsEffectTarget(int targetType)
{
    return targetType == TARGET_PARAMETER || targetType == TARGET_EQ;
}

// Gets the value as REAPER shows it, with automation. Returns false when there
// is none.
static bool GetTargetValue(const Target* target, double* value)
{
    double volume = 0;
    double pan = 0;
    switch (target->type)
    {
    case TARGET_VOLUME:
    case TARGET_PAN:
        if (!GetTrackUIVolPan(target->track, &volume, &pan))
        {
            return false;
        }
        *value = IsPan(target->type) ? pan : volume;
        return true;
    case TARGET_SEND_VOLUME:
    case TARGET_SEND_PAN:
        if (!GetTrackSendUIVolPan(target->track, target->send, &volume, &pan))
        {
            return false;
        }
        *value = IsPan(target->type) ? pan : volume;
        return true;
    case TARGET_PARAMETER:
        *value = TrackFX_GetParamNormalized(target->track, target->effect, target->parameter);
        return *value >= 0;
    case TARGET_EQ:
        *value = GetEqPosition(&target->eq);
        return true;
    default:
        return false;
    }
}

// Changes a volume or pan. A relative volume is in dB.
static void SetTargetValue(const Target* target, double value, bool isRelative)
{
    MediaTrack* track = target->track;
    switch (target->type)
    {
    case TARGET_VOLUME:
        CSurf_SetSurfaceVolume(track, CSurf_OnVolumeChange(track, value, isRelative), NULL);
        break;
    case TARGET_PAN:
        CSurf_SetSurfacePan(track, CSurf_OnPanChange(track, value, isRelative), NULL);
        break;
    case TARGET_SEND_VOLUME:
        CSurf_OnSendVolumeChange(track, target->send, value, isRelative);
        break;
    case TARGET_SEND_PAN:
        CSurf_OnSendPanChange(track, target->send, value, isRelative);
        break;
    default:
        break;
    }
}

// Writes the value, or nothing when there is none.
static void GetTargetText(const Target* target, char text[VALUE_TEXT_SIZE])
{
    double value = 0;
    memset(text, 0, VALUE_TEXT_SIZE);
    if (!GetTargetValue(target, &value))
    {
        return;
    }
    switch (target->type)
    {
    case TARGET_VOLUME:
    case TARGET_SEND_VOLUME:
        FormatVolume(value, text);
        break;
    case TARGET_PAN:
    case TARGET_SEND_PAN:
        FormatPan(value, text);
        break;
    case TARGET_PARAMETER:
    {
        char formatted[TEXT_SIZE] = "";
        TrackFX_GetFormattedParamValue(target->track, target->effect, target->parameter, formatted, TEXT_SIZE);
        // NOLINTNEXTLINE(readability-suspicious-call-argument): text is the output here
        int length = CopyDisplayText(text, formatted, STRIP_TEXT_SIZE - 1);
        while (length > 0 && (text[length - 1] == ' ' || text[length - 1] == '.'))
        {
            text[--length] = 0;
        }
        break;
    }
    case TARGET_EQ:
        GetEqText(&target->eq, text);
        break;
    default:
        break;
    }
}

// Writes the name of the parameter, or nothing when the target is none.
static void GetTargetName(const Target* target, char name[TEXT_SIZE])
{
    name[0] = 0;
    if (target->type == TARGET_PARAMETER)
    {
        TrackFX_GetParamName(target->track, target->effect, target->parameter, name, TEXT_SIZE);
    }
    else if (target->type == TARGET_EQ)
    {
        GetEqControlName(&target->eq, name);
    }
}

// Where a fader is when it shows the value, or -1 when there is none
static int GetTargetPos(const Target* target)
{
    double value = 0;
    if (!GetTargetValue(target, &value))
    {
        return -1;
    }
    if (IsEffectTarget(target->type))
    {
        return normalizedToInt14(value);
    }
    return IsPan(target->type) ? panToInt14(value) : volToInt14(value);
}

// Returns the kind of the EQ in the configuration.
static int GetEqToInsert(int configFlags)
{
    int kind = EQ_REAEQ + (configFlags >> CONFIG_EQ_SHIFT & CONFIG_EQ_MASK);
    return kind < EQ_KIND_COUNT ? kind : EQ_REAEQ;
}

static int GetLowestMode(int modemask)
{
    for (int mode = MODE_TRACK; mode <= MODE_PLUGIN; mode++)
    {
        if (modemask & 1 << (mode - 1))
        {
            return mode;
        }
    }
    return MODE_TRACK;
}

class CSurf_MCULive : public IReaperControlSurface
{
public:
    bool m_is_mcuex;
    bool m_is_default = true;
    int m_midi_in_dev;
    int m_midi_out_dev;
    int m_offset; // from the first unit on the same side of a split
    int m_offset_orig;
    int m_size;
    int m_cfg_flags; // CONFIG_FLAG_FADER_TOUCH_MODE etc
    int m_motor_delay_ms;
    std::unique_ptr<ThreadedMidiOutput> m_midiout;
    bool m_is_output_lost = false;  // the unit was so far behind that a message was dropped
    bool m_is_display_known = true; // false when a script sent SysEx, which can write the display, too
    midi_Input* m_midiin = nullptr;
    std::unique_ptr<MidiInbox> m_inbox; // for scripts

    double m_now = 0; // when the current Run() started

    int m_vol_lastpos[FADER_COUNT]; // where the motors were sent, or -1
    int m_motor_target[FADER_COUNT] = {};
    double m_motor_due[FADER_COUNT] = {}; // when to go there, or 0
    int m_pan_lastpos[FADER_COUNT];
    unsigned char m_mackie_lasttime[10];
    int m_mackie_lasttime_mode = -1;
    int m_mackie_modifiers = 0;
    int m_mackie_arrow_states = 0;
    int m_last_miscstate = -1; // &1=metronome, or -1

    int m_button_map[BUTTON_COUNT] = {};
    int m_button_remap[BUTTON_COUNT] = {};
    bool m_buttons_passthrough[BUTTON_COUNT];
    bool m_press_only_buttons[BUTTON_COUNT];
    int m_button_states[BUTTON_COUNT] = {};
    int m_button_last = -1;
    double m_button_last_time = 0;
    ButtonAction m_actions[ACTION_MAX]; // for the end of this Run()
    int m_action_count = 0;

    int m_page = -1; // lit page button
    int m_mode = MODE_TRACK;
    int m_modemask = 1 << (MODE_TRACK - 1);
    bool m_flipmode = false; // kept, but without effect, in plug-in mode
    bool m_is_split = false;

    // The track that plug-in mode is on: the last one that was selected, or that had
    // the last chosen effect.
    MediaTrack* m_track = nullptr;
    MediaTrack* m_selected_track = nullptr; // as last seen
    FocusedEffect m_next_effect = {};       // to show once no fader is touched, if it has a track

    // The effect that plug-in mode shows. Its GUID finds it again when the effects
    // change their order.
    MediaTrack* m_effect_track = nullptr;   // null when no effect is shown
    ReaProject* m_effect_project = nullptr; // another one can be active since
    GUID m_effect_guid = {};
    HWND m_effect_window = nullptr;                       // null when it was not opened here
    int m_parameter_page = 0;                             // or the chosen band of an EQ
    Equalizer m_equalizer = {};                           // when the effect is one
    ParameterMapping m_mapping;                           // of the effect; has no effect on an EQ
    bool m_is_mapping_stale = false;                      // a script has changed one
    bool m_is_following_eq = false;                       // a new track starts with its first EQ, whatever is open
    MediaTrack* m_searched_track = nullptr;               // has no EQ, unless its effects change
    int m_searched_count = 0;                             // of its effects
    MediaTrack* m_eq_missing_track = nullptr;             // has no EQ, as the one of the setting is not installed
    ParameterMove m_parameter_moves[2][STRIP_COUNT] = {}; // by CONTROL_
    signed char m_strip_lights[3 * STRIP_COUNT];          // solo, mute and select as last sent, or -1

    int m_fader_pos[FADER_COUNT] = {};
    int m_known_pos[FADER_COUNT];          // where each fader is, touched or not, or -1
    bool m_is_picked_up[FADER_COUNT] = {}; // the last move since a touch counted
    bool m_fader_touchstate[FADER_COUNT] = {};
    bool m_fader_has_sensor[FADER_COUNT] = {}; // has sent touch messages
    double m_fader_lasttouch[FADER_COUNT] = {};
    double m_fader_lastmove = 0;
    bool m_repos_faders = false;
    int m_master_control = MASTER_VOLUME;
    double m_master_change_time = 0;          // since then its moves don't count, or 0
    TouchedParameter m_master_parameter = {}; // for MASTER_PARAMETER
    ParameterMove m_master_move = {};         // of that parameter
    int m_encoder_pos[STRIP_COUNT] = {};
    double m_pan_lasttouch[STRIP_COUNT] = {};
    MediaTrack* m_moved_tracks[CONTROL_COUNT][FADER_COUNT] = {}; // what the last move changed,
    int m_moved_types[CONTROL_COUNT][FADER_COUNT] = {};          // as a track and a TARGET_

    double m_meter_db[STRIP_COUNT];
    double m_meter_time[STRIP_COUNT] = {};
    double m_time_display_refresh = 0;
    double m_arrow_lastrun = 0;
    double m_frameupd_lastrun = 0;

    char m_display[DISPLAY_SIZE] = {};                        // the text, also without a display
    char m_strip_texts[2][STRIP_COUNT][STRIP_TEXT_SIZE] = {}; // as last written, by row
    double m_value_display_lastrun = 0;
    bool m_is_value_display_stale = true; // write all values, changed or not

    char m_description[TEXT_SIZE] = "";
    char m_configtmp[TEXT_SIZE] = "";

    int GetBankOffset() const
    {
        return m_offset + 1 + GetBank(m_is_split);
    }

    bool IsFlipped() const
    {
        return m_flipmode && m_mode != MODE_PLUGIN;
    }

    bool IsEqShown() const
    {
        return m_equalizer.kind != EQ_NONE;
    }

    // The chosen band from 1, -1 while there is no EQ to show, or 0
    int GetEqBand() const
    {
        if (m_mode != MODE_PLUGIN)
        {
            return 0;
        }
        if (IsEqShown())
        {
            return m_parameter_page + 1;
        }
        return m_is_following_eq ? -1 : 0;
    }

    // Returns 0 to 7, MASTER_FADER, or -1 when the track is not on this unit.
    int GetStripIndex(MediaTrack* track) const
    {
        int id = CSurf_TrackToID(track, true);
        if (id == 0)
        {
            return MASTER_FADER < m_size ? MASTER_FADER : -1;
        }
        if (m_mode == MODE_PLUGIN)
        {
            return -1;
        }
        id -= GetBankOffset();
        return id >= 0 && id < STRIP_COUNT && id < m_size ? id : -1;
    }

    // The unit whose master fader is so many places left of the rightmost one, or null.
    // Extenders have none, and a script decides what its units do.
    static CSurf_MCULive* FindMasterUnit(int placesLeft)
    {
        for (int i = (int)g_mcu_list.size() - 1; i >= 0; i--)
        {
            CSurf_MCULive* mcu = g_mcu_list[i];
            if (mcu->m_is_mcuex || !mcu->m_is_default)
            {
                continue;
            }
            if (placesLeft == 0)
            {
                return mcu;
            }
            placesLeft--;
        }
        return nullptr;
    }

    // The unit whose master fader can control the last-touched parameter, or null: the
    // one left of the rightmost, or the only one
    static CSurf_MCULive* FindParameterUnit()
    {
        CSurf_MCULive* left = FindMasterUnit(1);
        CSurf_MCULive* mcu = left ? left : FindMasterUnit(0);
        return mcu && (mcu->m_cfg_flags & CONFIG_FLAG_LAST_TOUCHED) ? mcu : nullptr;
    }

    static void ReadTouch()
    {
        bool wasReading = g_is_reading_touch;
        g_is_reading_touch = FindParameterUnit() != nullptr;
        if (!g_is_reading_touch)
        {
            return;
        }
        g_reported_touch = GetTouchedParameter();
        if (!wasReading)
        {
            g_ignored_touch = g_reported_touch; // nobody knows who made it
        }
        else if (
            g_reported_touch.project == g_ignored_touch.project && !IsSameParameter(&g_reported_touch, &g_ignored_touch)
        )
        {
            g_ignored_touch = {}; // the user has touched something else, so this one counts next time
        }
    }

    static void MarkOwnTouch()
    {
        if (!FindParameterUnit())
        {
            return;
        }
        TouchedParameter answer = GetTouchedParameter();
        if (answer.track && !IsSameParameter(&answer, &g_reported_touch))
        {
            g_ignored_touch = answer;
        }
    }

    bool IsShowing(MediaTrack* track, const GUID* guid) const
    {
        return track && IsSameEffect(track, guid, m_effect_track, &m_effect_guid);
    }

    // Only touches in the effect that plug-in mode shows count. Others can report some by
    // themselves, such as a meter that writes automation.
    static void RememberTouch()
    {
        CSurf_MCULive* unit = FindParameterUnit();
        const CSurf_MCULive* mcu = unit ? unit->FindPluginUnit() : nullptr;
        if (!mcu
            || !mcu->IsShowing(g_reported_touch.track, &g_reported_touch.guid)
            || IsSameParameter(&g_reported_touch, &g_last_touch)
            || IsSameParameter(&g_reported_touch, &g_ignored_touch))
        {
            return;
        }
        EffectPlace effect = mcu->FindShownEffect();
        if (effect.parameterCount > 0 && !IsBypass(g_reported_touch.track, effect.index, g_reported_touch.parameter))
        {
            g_last_touch = g_reported_touch;
        }
    }

    // Whether the last touch is in the shown effect, and that has the parameter now
    bool HasLastTouch()
    {
        const CSurf_MCULive* mcu = FindPluginUnit();
        return mcu
            && mcu->IsShowing(g_last_touch.track, &g_last_touch.guid)
            && g_last_touch.parameter < mcu->FindShownEffect().parameterCount;
    }

    // Decides what the master fader controls. While it is held, it keeps what it
    // controls, so that the volume can't jump.
    void UpdateMasterFader()
    {
        if (!m_is_default)
        {
            if (m_master_control == MASTER_PARAMETER)
            {
                SetMasterControl(MASTER_NOTHING, {});
            }
            return;
        }
        if (IsFaderHeld(MASTER_FADER, m_now))
        {
            return;
        }
        if (FindParameterUnit() == this && HasLastTouch())
        {
            SetMasterControl(MASTER_PARAMETER, g_last_touch);
        }
        else
        {
            SetMasterControl(FindMasterUnit(0) == this ? MASTER_VOLUME : MASTER_NOTHING, {});
        }
    }

    void SetMasterControl(int control, TouchedParameter parameter)
    {
        if (control == m_master_control && IsSameParameter(&parameter, &m_master_parameter))
        {
            return;
        }
        ReleaseMasterParameter();
        m_master_control = control;
        m_master_parameter = parameter;
        m_master_move = {};
        m_master_change_time = m_now;
        m_pan_lastpos[MASTER_FADER] = -1; // so that REAPER's next one moves the motor
        if (HasMasterMotor() && !IsFaderHeld(MASTER_FADER, m_now))
        {
            SendMotor(MASTER_FADER, GetMasterPos());
        }
    }

    bool HasMasterMotor() const
    {
        return m_midiout && m_is_default && !m_is_mcuex && AreMotorsOn();
    }

    int GetMasterPos() const
    {
        Target target = GetMasterTarget();
        return std::max(GetTargetPos(&target), 0); // down when it controls nothing
    }

    // After a change of what it controls, the fader is not where it belongs yet, and
    // some units send moves for a moment after it is let go. Without touch messages, the
    // motor gets time to move it, and without a motor it has to reach the value anyway.
    bool IsMasterMoveIgnored() const
    {
        if (m_master_change_time == 0)
        {
            return false;
        }
        if (HasTouchState(MASTER_FADER))
        {
            return true;
        }
        return AreMotorsOn() && m_now - m_master_change_time < FADER_REPOS_SECONDS;
    }

    // Until it is released, nobody knows what the user wants with a fader that a script
    // has used. A reset can have hidden that it is held.
    void TakeMasterFaderBack()
    {
        m_master_change_time = m_now;
        if (IsFaderHeld(MASTER_FADER, m_now))
        {
            SetMasterControl(MASTER_NOTHING, {});
        }
        UpdateMasterFader();
    }

    EffectPlace FindMasterEffect() const
    {
        const TouchedParameter* touched = &m_master_parameter;
        int index = FindEffectInProject(touched->project, touched->track, &touched->guid);
        return {index, index < 0 ? 0 : GetParameterCount(touched->track, index)};
    }

    Target GetMasterTarget() const
    {
        Target target = {};
        if (m_master_control == MASTER_VOLUME)
        {
            target.track = GetTrackFromID(0);
            if (target.track)
            {
                target.type = IsFlipped() ? TARGET_PAN : TARGET_VOLUME;
            }
        }
        else if (m_master_control == MASTER_PARAMETER)
        {
            EffectPlace effect = FindMasterEffect();
            target.track = m_master_parameter.track;
            target.effect = effect.index;
            target.parameter = m_master_parameter.parameter;
            target.type = target.parameter < effect.parameterCount ? TARGET_PARAMETER : TARGET_NONE;
        }
        return target;
    }

    bool IsOnMasterFader(MediaTrack* track) const
    {
        if (MASTER_FADER >= m_size || m_master_control != MASTER_VOLUME)
        {
            return false;
        }
        return g_output_track ? track == g_output_track : CSurf_TrackToID(track, true) == 0;
    }

    // Returns -1 when the effect that was shown is gone.
    int GetEffectIndex() const
    {
        return FindEffectInProject(m_effect_project, m_effect_track, &m_effect_guid);
    }

    EffectPlace FindShownEffect() const
    {
        int index = GetEffectIndex();
        return {index, index < 0 ? 0 : GetParameterCount(m_effect_track, index)};
    }

    Target GetTarget(int control, int strip) const
    {
        return GetTarget(control, strip, FindShownEffect());
    }

    // The one place that decides what a fader or V-Pot controls.
    Target GetTarget(int control, int strip, EffectPlace effect) const
    {
        if (strip == MASTER_FADER)
        {
            return GetMasterTarget();
        }
        if (m_mode == MODE_PLUGIN)
        {
            return GetEffectTarget(control, strip, effect);
        }

        bool isPan = (control == CONTROL_FADER) == IsFlipped();
        Target target = {};
        target.track = GetTrackFromID(strip + GetBankOffset());
        if (!target.track)
        {
            return target;
        }
        if (m_mode != MODE_SENDS)
        {
            target.type = isPan ? TARGET_PAN : TARGET_VOLUME;
            return target;
        }
        int idx = GetSendIndex(target.track, GetSelectedTrack(0, 0));
        if (idx < 0)
        {
            return target;
        }
        target.type = isPan ? TARGET_SEND_PAN : TARGET_SEND_VOLUME;
        target.send = GetSurfaceSendIndex(target.track, idx);
        return target;
    }

    // The V-Pots control the chosen band of an EQ, and the faders the gains of the
    // eight bands around it.
    Target GetEffectTarget(int control, int strip, EffectPlace effect) const
    {
        Target target = {};
        int count = effect.parameterCount;
        target.track = m_effect_track;
        target.effect = effect.index;
        if (!IsEqShown())
        {
            int number = (m_parameter_page * STRIP_COUNT) + strip;
            int mapped = GetMappedParameter(&m_mapping, control, number);
            target.parameter = mapped < 0 ? number : mapped;
            if (target.parameter < count)
            {
                target.type = TARGET_PARAMETER;
            }
            return target;
        }

        target.eq = {m_effect_track, effect.index, &m_equalizer, m_parameter_page, strip};
        if (control == CONTROL_FADER)
        {
            target.eq.band += strip - (m_parameter_page % STRIP_COUNT);
            target.eq.id = EQ_GAIN;
        }
        if (count == 0 || count != m_equalizer.parameterCount || !HasEqControl(&target.eq))
        {
            return target;
        }
        target.type = TARGET_EQ;
        target.parameter = GetEqParameter(&target.eq);
        return target;
    }

    // Whether a fader without a motor controls its value after a move between two
    // positions: it has reached the value, or a switch or stepped parameter has not
    // changed since the fader moved it.
    bool IsInControl(int fader, int from, int to) const
    {
        Target target = GetTarget(CONTROL_FADER, fader);
        int pos = GetTargetPos(&target);
        if (from < 0 || pos < 0)
        {
            return false;
        }
        if (IsEffectTarget(target.type))
        {
            const ParameterMove* move =
                fader == MASTER_FADER ? &m_master_move : &m_parameter_moves[CONTROL_FADER][fader];
            if (move->parameter == target.parameter
                && normalizedToInt14(move->wanted) == from
                && normalizedToInt14(move->result) == pos)
            {
                return true;
            }
        }
        return pos >= std::min(from, to) - PICKUP_TOLERANCE && pos <= std::max(from, to) + PICKUP_TOLERANCE;
    }

    // Writes the value of a fader. With the motors off, a mark shows which way the
    // fader has to go to reach it.
    void GetFaderText(int fader, char text[VALUE_TEXT_SIZE]) const
    {
        Target target = GetTarget(CONTROL_FADER, fader);
        GetTargetText(&target, text);
        int pos = m_known_pos[fader];
        if (!text[0] || AreMotorsOn() || IsInControl(fader, pos, pos))
        {
            return;
        }
        if (pos < 0)
        {
            AddPickupMark(text, '?');
        }
        else
        {
            AddPickupMark(text, pos < GetTargetPos(&target) ? '^' : 'v');
        }
    }

    bool AreMotorsOn() const
    {
        return !(m_cfg_flags & CONFIG_FLAG_MOTORS_OFF);
    }

    // The functions that send return false when the message is dropped.
    bool Send(int status, int data1, int data2)
    {
        bool isSent = m_midiout->Send(status, data1, data2);
        m_is_output_lost = m_is_output_lost || !isSent;
        return isSent;
    }

    bool SendFader(int fader, int value)
    {
        return Send(0xe0 + fader, value & 0x7f, (value >> 7) & 0x7f);
    }

    bool SendEncoder(int encoder, int value)
    {
        return Send(0xb0, 0x30 + encoder, 1 + ((value * 11) >> 7));
    }

    bool SendButton(int button, int value)
    {
        return Send(0x90, button, value);
    }

    void SendSysex(const unsigned char* data, int size)
    {
        unsigned char message[DISPLAY_SIZE + 16] = {0xf0, 0x00, 0x00, 0x66, (unsigned char)(m_is_mcuex ? 0x15 : 0x14)};
        memcpy(message + 5, data, size);
        message[5 + size] = 0xf7;
        if (!m_midiout->SendBytes(message, 6 + size))
        {
            m_is_output_lost = true;
        }
    }

    void SetMeterMode(int strip)
    {
        unsigned char data[] = {0x20, (unsigned char)strip, 0x03};
        SendSysex(data, sizeof(data));
        Send(0xd0, (strip << 4) | 0xf, 0);
    }

    void SendBankNumber(int offset)
    {
        Send(0xb0, 0x40 + 11, '0' + ((offset + 1) / 10 % 10));
        Send(0xb0, 0x40 + 10, '0' + ((offset + 1) % 10));
    }

    // Whether the unit shows the text already, padded with spaces to `pad` characters.
    bool IsOnDisplay(int pos, const char* text, int pad) const
    {
        if (m_is_output_lost || !m_is_display_known || !text || pos < 0 || pos >= DISPLAY_SIZE)
        {
            return false;
        }
        pad = std::min(std::max(pad, 0), DISPLAY_SIZE - pos);
        char padded[DISPLAY_SIZE];
        memset(padded, ' ', sizeof(padded));
        CopyDisplayText(padded, text, pad);
        return !memcmp(m_display + pos, padded, pad);
    }

    // Writes the text, padded with spaces to `pad` characters.
    void UpdateMackieDisplay(int pos, const char* text, int pad)
    {
        if (!text || pos < 0 || pos >= DISPLAY_SIZE)
        {
            return;
        }
        pad = std::min(std::max(pad, 0), DISPLAY_SIZE - pos);

        memset(m_display + pos, ' ', pad);
        CopyDisplayText(m_display + pos, text, pad);
        if (!m_midiout)
        {
            return;
        }

        // One message per row, as a message holds up to 100 characters.
        for (int sent = 0; sent < pad;)
        {
            int position = pos + sent;
            int size = std::min(pad - sent, DISPLAY_ROW_SIZE - (position % DISPLAY_ROW_SIZE));
            unsigned char data[2 + DISPLAY_ROW_SIZE] = {0x12, (unsigned char)position};
            memcpy(data + 2, m_display + position, size);
            SendSysex(data, 2 + size);
            sent += size;
        }
    }

    // A hand can be on a fader meanwhile. Whether the unit tells so, and when the fader
    // moved last, is therefore kept.
    void MCUReset()
    {
        memset(m_mackie_lasttime, 0, sizeof(m_mackie_lasttime));
        memset(m_fader_touchstate, 0, sizeof(m_fader_touchstate));
        memset(m_known_pos, 0xff, sizeof(m_known_pos));
        memset(m_pan_lasttouch, 0, sizeof(m_pan_lasttouch));
        m_mackie_modifiers = 0;
        m_mackie_arrow_states = 0;
        UpdateMackieDisplay(0, SPLASH_MESSAGE, DISPLAY_SIZE);
        m_is_display_known = true;
        SendEverything();
    }

    // Sends all that the unit shows, together with a refresh, for when it can show
    // something else than what was sent last.
    void SendEverything()
    {
        ResetCachedVolPanStates();
        m_mackie_lasttime_mode = -1;
        m_last_miscstate = -1;
        m_is_value_display_stale = true;

        if (!m_midiout)
        {
            return;
        }

        if (!m_is_mcuex)
        {
            SendButton(0x33, 0x7f); // follows the mixer, not the track panel
            SendButton(0x64, 0);
            SendButton(0x65, 0);
        }
        UpdateModeLeds();
        ResetPage();
        for (int strip = 0; strip < STRIP_COUNT; strip++)
        {
            SetMeterMode(strip);
        }
    }

    void OnMCUReset(MIDI_event_t* evt)
    {
        // The host connection query, which a unit sends when it boots. The bytes
        // after it differ between units.
        const unsigned char* bytes = evt->midi_message;
        const unsigned char header[] = {0xf0, 0x00, 0x00, 0x66};
        if (evt->size < 7
            || memcmp(bytes, header, sizeof(header)) != 0
            // NOLINTNEXTLINE(clang-analyzer-security.ArrayBound): a longer message goes on after the end of its struct
            || (bytes[4] != 0x14 && bytes[4] != 0x15)
            || bytes[5] != 0x01)
        {
            return;
        }
        MCUReset();
        g_is_refresh_needed = true;
    }

    void OnFaderMove(int fader, int value)
    {
        m_fader_lastmove = m_now;
        if (!m_fader_has_sensor[fader])
        {
            m_fader_lasttouch[fader] = m_now;
        }

        int lastPos = m_known_pos[fader] < 0 ? value : m_known_pos[fader];
        m_known_pos[fader] = value;

        // A unit pulls a released fader back to where it was last sent, so a motor
        // that has to stay still needs every move, whatever comes of it.
        if (!AreMotorsOn() && m_midiout)
        {
            SendFader(fader, value);
        }

        bool isIgnored = (m_cfg_flags & CONFIG_FLAG_FADER_TOUCH_MODE) && !m_fader_touchstate[fader];

        if (!m_is_default)
        {
            if (!isIgnored && m_fader_pos[fader] != value)
            {
                m_fader_pos[fader] = value;
                if (AreMotorsOn() && m_midiout)
                {
                    SendFader(fader, value); // keeps the motor where the user put it
                }
            }
            return;
        }

        if (fader > MASTER_FADER)
        {
            return;
        }
        if (isIgnored || (fader == MASTER_FADER && IsMasterMoveIgnored()))
        {
            m_repos_faders = AreMotorsOn();
            return;
        }
        m_fader_pos[fader] = value;
        m_is_picked_up[fader] = AreMotorsOn() || IsInControl(fader, lastPos, value);
        if (!m_is_picked_up[fader])
        {
            return;
        }

        Target target = GetTarget(CONTROL_FADER, fader);
        m_moved_tracks[CONTROL_FADER][fader] = target.track;
        m_moved_types[CONTROL_FADER][fader] = target.type;
        if (!target.type)
        {
            m_vol_lastpos[fader] = -1; // the motor is not there anymore
            m_motor_due[fader] = 0;
            return;
        }
        if (AreMotorsOn() && m_midiout)
        {
            SendMotor(fader, value);
        }
        if (target.type == TARGET_EQ && target.eq.band != m_parameter_page)
        {
            SetParameterPage(target.eq.band);
        }
        if (IsEffectTarget(target.type))
        {
            SetParameter(CONTROL_FADER, fader, &target, value / FADER_MAX);
        }
        else
        {
            SetTargetValue(&target, IsPan(target.type) ? int14ToPan(value) : int14ToVol(value), false);
        }
    }

    void OnRotaryEncoder(int encoder, int value)
    {
        int steps = value & 0x40 ? -(value & 0x3f) : value & 0x3f;
        m_pan_lasttouch[encoder] = m_now;
        m_encoder_pos[encoder] = steps;
        if (!m_is_default)
        {
            return;
        }

        Target target = GetTarget(CONTROL_ENCODER, encoder);
        m_moved_tracks[CONTROL_ENCODER][encoder] = target.track;
        m_moved_types[CONTROL_ENCODER][encoder] = target.type;
        double change = steps / 31.0;
        if (target.type == TARGET_PARAMETER)
        {
            TurnParameter(encoder, &target, steps);
        }
        else if (target.type == TARGET_EQ)
        {
            TurnEq(encoder, &target, steps);
        }
        else
        {
            SetTargetValue(&target, IsPan(target.type) ? change : change * 11.0, true);
        }
    }

    void SetParameter(int control, int strip, const Target* target, double value)
    {
        if (target->type == TARGET_EQ)
        {
            SetEqGain(&target->eq, value);
        }
        else
        {
            TrackFX_SetParamNormalized(target->track, target->effect, target->parameter, value);
        }
        RememberMove(control, strip, target, value);
    }

    void RememberMove(int control, int strip, const Target* target, double wanted)
    {
        ParameterMove* move = strip == MASTER_FADER ? &m_master_move : &m_parameter_moves[control][strip];
        if (move->isHeld && move->parameter != target->parameter)
        {
            ReleaseParameter(move, target->track, target->effect);
        }
        move->parameter = target->parameter;
        move->wanted = wanted;
        GetTargetValue(target, &move->result);
        move->isHeld = true;
    }

    void TurnEq(int encoder, const Target* target, int steps)
    {
        TurnEqControl(&target->eq, steps);
        RememberMove(CONTROL_ENCODER, encoder, target, GetEqPosition(&target->eq));
    }

    void TurnParameter(int encoder, const Target* target, int steps)
    {
        MediaTrack* track = target->track;
        double step = 0;
        double smallStep = 0;
        double largeStep = 0;
        bool isToggle = false;
        double minimum = 0;
        double maximum = 0;
        double middle = 0;
        double pluginValue = TrackFX_GetParamEx(track, target->effect, target->parameter, &minimum, &maximum, &middle);
        bool hasSteps = TrackFX_GetParameterStepSizes(
            track,
            target->effect,
            target->parameter,
            &step,
            &smallStep,
            &largeStep,
            &isToggle
        );
        if (hasSteps && isToggle)
        {
            step = maximum - minimum;
        }
        // JSFX report the resolution of continuous parameters as their step.
        if (hasSteps && step >= PARAMETER_STEP * (maximum - minimum))
        {
            pluginValue = std::min(std::max(pluginValue + (steps * step), minimum), maximum);
            TrackFX_SetParam(track, target->effect, target->parameter, pluginValue);
            double result = TrackFX_GetParamNormalized(track, target->effect, target->parameter);
            RememberMove(CONTROL_ENCODER, encoder, target, result);
            return;
        }

        double value = TrackFX_GetParamNormalized(track, target->effect, target->parameter);
        const ParameterMove* move = &m_parameter_moves[CONTROL_ENCODER][encoder];
        if (move->parameter == target->parameter && move->result == value)
        {
            value = move->wanted;
        }
        SetParameter(CONTROL_ENCODER, encoder, target, std::min(std::max(value + (steps * PARAMETER_STEP), 0.0), 1.0));
    }

    bool IsHolding(MediaTrack* track, const GUID* guid, int parameter) const
    {
        TouchedParameter held = {track, nullptr, *guid, parameter};
        if (m_master_move.isHeld && IsSameParameter(&held, &m_master_parameter))
        {
            return true;
        }
        if (!IsShowing(track, guid))
        {
            return false;
        }
        for (int control = CONTROL_FADER; control <= CONTROL_ENCODER; control++)
        {
            for (int strip = 0; strip < STRIP_COUNT; strip++)
            {
                const ParameterMove* move = &m_parameter_moves[control][strip];
                if (move->isHeld && move->parameter == parameter)
                {
                    return true;
                }
            }
        }
        return false;
    }

    // REAPER keeps a parameter at the value it got, also against automation, until
    // it hears that the edit has ended. Several faders and V-Pots can hold the same
    // one, also on other units. The effect is -1 when it is gone.
    static void ReleaseParameter(ParameterMove* released, MediaTrack* track, int effect)
    {
        released->isHeld = false;
        const GUID* guid = effect >= 0 ? TrackFX_GetFXGUID(track, effect) : nullptr;
        if (!guid || released->parameter < 0)
        {
            return;
        }
        for (const CSurf_MCULive* mcu : g_mcu_list)
        {
            if (mcu->IsHolding(track, guid, released->parameter))
            {
                return;
            }
        }
        TrackFX_EndParamEdit(track, effect, released->parameter);
    }

    // Releases what is no longer touched, or everything on the strips.
    void ReleaseParameters(bool isForced)
    {
        int effect = GetEffectIndex();
        for (int control = CONTROL_FADER; control <= CONTROL_ENCODER; control++)
        {
            for (int strip = 0; strip < STRIP_COUNT; strip++)
            {
                ParameterMove* move = &m_parameter_moves[control][strip];
                if (!move->isHeld)
                {
                    continue;
                }
                bool isTouched =
                    control == CONTROL_FADER ? IsFaderTouched(strip, m_now) : IsEncoderTouched(strip, m_now);
                if (!isTouched || isForced)
                {
                    ReleaseParameter(move, m_effect_track, effect);
                }
            }
        }
    }

    void ReleaseMasterParameter()
    {
        if (m_master_move.isHeld)
        {
            ReleaseParameter(&m_master_move, m_master_parameter.track, FindMasterEffect().index);
        }
    }

    bool IsFollowingFocus() const
    {
        return !(m_cfg_flags & CONFIG_FLAG_FOLLOW_OFF);
    }

    // Tells the units when an effect gets the focus, also when it has had it before.
    // The windows that a unit opens get it too, but they are of the effect that it
    // shows. The other units therefore stay where they are when one shows the effect.
    static void ReadFocus()
    {
        FocusedEffect last = g_focus;
        g_focus = GetFocusedEffect();
        if (!g_focus.isFocused
            || (last.isFocused && IsSameEffect(last.track, &last.guid, g_focus.track, &g_focus.guid)))
        {
            return;
        }
        bool isShown = false;
        for (const CSurf_MCULive* mcu : g_mcu_list)
        {
            isShown = isShown || mcu->IsShowing(g_focus.track, &g_focus.guid);
        }
        for (CSurf_MCULive* mcu : g_mcu_list)
        {
            if (!isShown)
            {
                mcu->m_next_effect = g_focus;
            }
            else if (mcu->IsShowing(g_focus.track, &g_focus.guid))
            {
                mcu->m_next_effect = {};
            }
        }
    }

    // Decides what plug-in mode shows: an effect of the track that was selected last,
    // or the effect that got the focus or was chosen on the unit since.
    void FollowReaper()
    {
        ReadFocus();
        if (m_is_default && m_mode == MODE_PLUGIN)
        {
            FollowSelectedTrack();
            FollowFocusedEffect();
        }
        else
        {
            m_track = nullptr;
            m_selected_track = nullptr;
            m_next_effect = {};
            ShowEffect(nullptr, -1);
        }

        // Also after adding or removing a band, or when the effect goes offline or online
        EffectPlace effect = FindShownEffect();
        if (effect.index >= 0 && (m_is_mapping_stale || effect.parameterCount != m_equalizer.parameterCount))
        {
            ReadEffect(effect.index);
        }

        if (m_eq_missing_track && (m_eq_missing_track != m_track || m_effect_track))
        {
            m_eq_missing_track = nullptr;
            m_is_value_display_stale = true;
        }
    }

    void FollowSelectedTrack()
    {
        ReadSelectedTrack();
        if (m_effect_track != m_track || GetEffectIndex() < 0)
        {
            ShowEffect(m_track, GetStartEffect());
        }
    }

    void ReadSelectedTrack()
    {
        MediaTrack* selected = GetSelectedTrack2(0, 0, true);
        bool isNew = selected != m_selected_track;
        if (isNew || (m_track && !ValidatePtr2(0, m_track, "MediaTrack*")))
        {
            m_track = selected;
        }
        if (isNew && m_next_effect.track != selected)
        {
            m_next_effect = {};
        }
        m_selected_track = selected;
    }

    // Finds the first EQ of the track, or -1, without a search on every update while
    // there is none.
    int FindFirstEq()
    {
        int count = TrackFX_GetCount(m_track);
        if (m_track == m_searched_track && count == m_searched_count)
        {
            return -1;
        }
        int index = FindEq(m_track);
        m_searched_track = index < 0 ? m_track : nullptr;
        m_searched_count = count;
        return index;
    }

    // The effect that a new track starts with, or -1
    int GetStartEffect()
    {
        if (!m_track)
        {
            return -1;
        }
        if (m_is_following_eq)
        {
            return FindFirstEq();
        }
        if (!IsFollowingFocus())
        {
            return 0;
        }
        if (g_focus.track == m_track)
        {
            return FindEffect(m_track, &g_focus.guid);
        }
        return std::max(TrackFX_GetChainVisible(m_track), 0); // negative when it shows none
    }

    void FollowFocusedEffect()
    {
        MediaTrack* track = m_next_effect.track;
        if (!track || IsAnyFaderTouched())
        {
            return;
        }
        GUID guid = m_next_effect.guid;
        m_next_effect = {};
        if (IsFollowingFocus() && ValidatePtr2(0, track, "MediaTrack*"))
        {
            ChooseEffect(track, FindEffect(track, &guid));
        }
    }

    bool IsAnyFaderTouched() const
    {
        for (int i = 0; i < STRIP_COUNT; i++)
        {
            if (IsFaderTouched(i, m_now))
            {
                return true;
            }
        }
        return false;
    }

    // Shows an effect that was chosen on the unit or in REAPER. Changing tracks goes
    // on with EQs only after an EQ.
    void ChooseEffect(MediaTrack* track, int index)
    {
        if (index < 0)
        {
            return;
        }
        m_track = track;
        m_next_effect = {};
        ShowEffect(track, index);
        m_is_following_eq = m_is_following_eq && IsEqShown();
    }

    // Shows an effect that was chosen on the unit in the FX chain window, when that is
    // open. "chain_sel" exists since REAPER 7.06, and unlike TrackFX_Show() it leaves
    // the keyboard focus alone. An effect with a floating window is left out, as REAPER
    // would give the focus to that window.
    void ShowInChain(MediaTrack* track, int index) const
    {
        if (!IsFollowingFocus() || index < 0 || TrackFX_GetFloatingWindow(track, index))
        {
            return;
        }
        int visible = TrackFX_GetChainVisible(track); // -1 when the window is closed
        if (visible == -1 || visible == index)
        {
            return;
        }
        char text[VALUE_TEXT_SIZE] = "";
        snprintf(text, sizeof(text), "%d", index);
        TrackFX_SetNamedConfigParm(track, index, "chain_sel", text);
    }

    // Finds out whether the shown effect is an EQ, what bands it has, and what is
    // mapped for it.
    void ReadEffect(int effect)
    {
        bool wasEq = IsEqShown();
        char identifier[IDENTIFIER_SIZE] = ""; // stays empty while the effect is offline
        m_equalizer = {};
        if (effect >= 0)
        {
            DescribeEq(&m_equalizer, m_effect_track, effect);
            TrackFX_GetNamedConfigParm(m_effect_track, effect, "fx_ident", identifier, sizeof(identifier));
        }
        LoadMapping(&m_mapping, identifier);
        m_is_mapping_stale = false;
        if (m_equalizer.parameterCount > 0) // an effect that is offline keeps its page
        {
            m_parameter_page = std::min(m_parameter_page, GetLastParameterPage());
        }
        ShowPage();
        if (wasEq != IsEqShown())
        {
            for (CSurf_MCULive* mcu : g_mcu_list)
            {
                mcu->UpdateModeLeds();
            }
        }
    }

    // Shows nothing when there is no such effect.
    void ShowEffect(MediaTrack* track, int index)
    {
        const GUID* guid = track && index >= 0 ? TrackFX_GetFXGUID(track, index) : nullptr;
        if (!guid && !m_effect_track)
        {
            return;
        }
        if (guid && index == GetEffectIndex() && track == m_effect_track)
        {
            return;
        }

        ReleaseParameters(true);
        memset(m_parameter_moves, 0, sizeof(m_parameter_moves));
        CloseEffectWindow();
        m_effect_track = guid ? track : nullptr;
        m_effect_project = EnumProjects(-1, nullptr, 0);
        m_effect_guid = guid ? *guid : GUID();
        m_parameter_page = 0;
        ReadEffect(guid ? index : -1);

        if (guid && (m_cfg_flags & CONFIG_FLAG_EFFECT_WINDOW) && !TrackFX_GetOpen(track, index))
        {
            TrackFX_Show(track, index, 3);
            m_effect_window = TrackFX_GetFloatingWindow(track, index);
        }
    }

    // A window that the user has opened since has another handle, and stays open.
    void CloseEffectWindow()
    {
        int index = GetEffectIndex();
        HWND window = m_effect_window;
        m_effect_window = nullptr;
        if (window && index >= 0 && TrackFX_GetFloatingWindow(m_effect_track, index) == window)
        {
            TrackFX_Show(m_effect_track, index, 2);
        }
    }

    // Returns false for the buttons that do the same in all modes.
    bool OnPluginButton(int button)
    {
        int strip = button % STRIP_COUNT;
        if (button <= 0x07)
        {
            SetParameterPage(button);
        }
        else if (button >= 0x10 && button <= 0x17)
        {
            OnEffectMute(strip);
        }
        else if (button >= 0x18 && button <= 0x27) // select, or pushing a V-Pot
        {
            OnEffectSelect(strip);
        }
        else if (button == 0x2e || button == 0x54)
        {
            SetParameterPage(std::min(m_parameter_page - 1, GetLastParameterPage()));
        }
        else if (button == 0x2f || button == 0x55)
        {
            SetParameterPage(m_parameter_page + 1);
        }
        else if (button == 0x30 || button == 0x31)
        {
            SelectNextTrack(button == 0x31 ? 1 : -1);
        }
        else
        {
            return button <= 0x0f || button == 0x32 || button == 0x5d; // solo and flip do nothing
        }
        return true;
    }

    int GetLastParameterPage() const
    {
        if (IsEqShown())
        {
            return std::max(m_equalizer.bandCount - 1, 0);
        }
        int last = std::max(FindShownEffect().parameterCount - 1, GetLastMappedNumber(&m_mapping));
        return std::max(last, 0) / STRIP_COUNT;
    }

    void SetParameterPage(int page)
    {
        if (page < 0 || page > GetLastParameterPage())
        {
            return;
        }
        m_parameter_page = page;
        ShowPage();
    }

    void OnEffectMute(int index) const
    {
        if (m_effect_track && index < TrackFX_GetCount(m_effect_track))
        {
            TrackFX_SetEnabled(m_effect_track, index, !TrackFX_GetEnabled(m_effect_track, index));
        }
    }

    void OnEffectSelect(int index)
    {
        if (!m_effect_track || index >= TrackFX_GetCount(m_effect_track))
        {
            return;
        }
        ShowInChain(m_effect_track, index);
        ChooseEffect(m_effect_track, index);
    }

    // This unit while it is in plug-in mode, otherwise the first one that is, or null
    CSurf_MCULive* FindPluginUnit()
    {
        if (m_mode == MODE_PLUGIN)
        {
            return this;
        }
        for (CSurf_MCULive* mcu : g_mcu_list)
        {
            if (mcu->m_mode == MODE_PLUGIN && mcu->m_is_default)
            {
                return mcu;
            }
        }
        return nullptr;
    }

    void OnEqButton()
    {
        CSurf_MCULive* mcu = FindPluginUnit();
        if (mcu && mcu->IsEqShown())
        {
            OnModeSet(MODE_PLUGIN); // goes back to the tracks
            return;
        }
        if (!mcu)
        {
            OnModeSet(MODE_PLUGIN);
            mcu = FindPluginUnit();
        }
        if (mcu)
        {
            mcu->ShowEq();
        }
    }

    // Shows the first EQ of the track, and inserts one when there is none.
    void ShowEq()
    {
        m_is_following_eq = true;
        m_next_effect = {};
        ReadSelectedTrack();
        if (!m_track)
        {
            return;
        }
        int index = FindEq(m_track);
        if (index < 0)
        {
            index = InsertEq(m_track, GetEqToInsert(m_cfg_flags));
        }
        ShowInChain(m_track, index);
        ShowEffect(m_track, index);
        if (index < 0)
        {
            m_eq_missing_track = m_track;
            m_is_value_display_stale = true;
        }
    }

    // Skips tracks that the mixer doesn't show.
    void SelectNextTrack(int direction) const
    {
        int id = m_track ? std::max(CSurf_TrackToID(m_track, true), 0) : 0;
        MediaTrack* track = id + direction > 0 ? CSurf_TrackFromID(id + direction, true) : nullptr;
        if (track)
        {
            OnChannelSelect(track, false);
        }
    }

    void OnJogWheel(int value) const
    {
        if (!m_is_default)
        {
            return;
        }
        if (value >= 0x41)
        {
            CSurf_OnRewFwd(0, 0x40 - value);
        }
        else if (value > 0 && value < 0x40)
        {
            CSurf_OnRewFwd(0, value);
        }
    }

    void OnMute(MediaTrack* tr)
    {
        if (m_mode != MODE_SENDS)
        {
            CSurf_SetSurfaceMute(tr, CSurf_OnMuteChange(tr, -1), NULL);
            return;
        }

        MediaTrack* target = GetSelectedTrack(0, 0);
        if (!target || target == tr)
        {
            return;
        }
        int idx = GetSendIndex(tr, target);
        bool isMuted = true;
        if (idx < 0)
        {
            idx = CreateTrackSend(tr, target);
        }
        else
        {
            isMuted = GetTrackSendInfo_Value(tr, 0, idx, "B_MUTE") != 0;
        }
        if (idx < 0)
        {
            return;
        }
        SetTrackSendInfo_Value(tr, 0, idx, "B_MUTE", !isMuted);
        SetSurfaceMute(tr, !isMuted);
    }

    static void OnSolo(MediaTrack* tr, bool isDoubleClick)
    {
        if (isDoubleClick)
        {
            SoloAllTracks(0);
        }
        CSurf_SetSurfaceSolo(tr, CSurf_OnSoloChange(tr, isDoubleClick ? 1 : -1), NULL);
    }

    // The first press selects only this track, so the second one of a double
    // press leaves nothing selected.
    void OnChannelSelect(MediaTrack* tr, bool isDoubleClick) const
    {
        if (!isDoubleClick)
        {
            SetOnlyTrackSelected(tr);
        }
        for (CSurf_MCULive* mcu : g_mcu_list) // for plug-in mode, also when it was selected already
        {
            mcu->m_track = tr;
            mcu->m_next_effect = {};
        }
        // this will automatically update the surface
        CSurf_OnSelectedChange(tr, isDoubleClick ? -1 : 1);
        RefreshSends();
    }

    // The send faders show the sends to the selected track.
    void RefreshSends() const
    {
        if (g_is_split || m_mode == MODE_SENDS)
        {
            g_is_refresh_needed = true;
        }
    }

    // Buttons that REAPER doesn't have a mode for yet are left to scripts.
    void OnModeSet(int mode) const
    {
        int bit = 1 << (mode - 1);
        if (g_mcu_list.size() == 1)
        {
            g_mode_is_global = 0xff;
            g_split_point_idx = -1;
        }

        int modemask = m_modemask;
        if (mode == MODE_TRACK && (g_mode_is_global & bit)) // also ends a split
        {
            modemask = bit;
        }
        else if (modemask & bit)
        {
            modemask &= ~bit;
        }
        else if (g_mode_is_global & bit)
        {
            modemask = (modemask & ~g_mode_is_global) | bit;
        }
        else
        {
            modemask = (modemask & g_mode_is_global) | bit;
        }
        if (!(modemask & g_mode_is_global))
        {
            modemask |= 1 << (MODE_TRACK - 1);
        }

        int splitModes = modemask & ~g_mode_is_global;
        int splitOffset = -1;
        g_is_split = 0;
        for (int i = 0; i < (int)g_mcu_list.size(); i++)
        {
            CSurf_MCULive* mcu = g_mcu_list[i];
            mcu->m_is_split = splitModes && i >= g_split_point_idx;
            mcu->m_offset = mcu->m_offset_orig;
            if (mcu->m_is_split)
            {
                if (splitOffset < 0)
                {
                    splitOffset = mcu->m_offset_orig;
                }
                mcu->m_offset -= splitOffset;
                g_is_split = 1;
            }
            mcu->m_modemask = modemask;
            memset(mcu->m_motor_due, 0, sizeof(mcu->m_motor_due)); // for the old mode
            mcu->m_mode = GetLowestMode(mcu->m_is_split ? splitModes : modemask & g_mode_is_global);
            if (mcu->m_mode != MODE_PLUGIN)
            {
                mcu->m_is_following_eq = false;
            }
            mcu->UpdateModeLeds();
        }
        for (CSurf_MCULive* mcu : g_mcu_list)
        {
            mcu->ShowPage();
        }

        CSurf_ResetAllCachedVolPanStates();
        g_is_refresh_needed = true;
    }

    void UpdateModeLeds()
    {
        if (!m_midiout || !m_is_default)
        {
            return;
        }
        int isTrack = m_modemask & 1 << (MODE_TRACK - 1) ? 1 : 0;
        int isSends = m_modemask & 1 << (MODE_SENDS - 1) ? 1 : 0;
        int isPlugin = m_modemask & 1 << (MODE_PLUGIN - 1) ? 1 : 0;
        SendButton(0x28, isTrack);
        SendButton(0x29, isSends);
        SendButton(0x5b, isSends);
        SendButton(0x2b, isPlugin);
        SendButton(0x5c, isPlugin);
        int isEq = 0;
        for (const CSurf_MCULive* mcu : g_mcu_list)
        {
            if (mcu->IsEqShown())
            {
                isEq = 1;
            }
        }
        SendButton(0x2c, isEq);
        SendButton(0x5f, isEq);
        SendButton(0x32, IsFlipped() ? 1 : 0);
        SendButton(0x5d, IsFlipped() ? 1 : 0);
    }

    void OnFlip()
    {
        m_flipmode = !m_flipmode;
        UpdateModeLeds();
        CSurf_ResetAllCachedVolPanStates();
        g_is_refresh_needed = true;
    }

    static void SetBit(int* states, int bit, bool isSet)
    {
        if (isSet)
        {
            *states |= 1 << bit;
        }
        else
        {
            *states &= ~(1 << bit);
        }
    }

    void OnTouch(int fader, bool isTouched)
    {
        m_fader_touchstate[fader] = isTouched;
        m_fader_has_sensor[fader] = true;
        m_is_picked_up[fader] = false;
        if (fader == MASTER_FADER && isTouched)
        {
            m_master_change_time = 0;
        }
        if (isTouched)
        {
            m_fader_lasttouch[fader] = m_now;
        }
        else
        {
            g_motors_follow_until = m_now + MOTOR_FOLLOW_SECONDS;
        }
    }

    void AddAction(int command, int button)
    {
        if (m_action_count < ACTION_MAX)
        {
            m_actions[m_action_count++] = {command, button, m_mackie_modifiers};
        }
    }

    // REAPER deletes the surface at once when an action quits it, resets the control
    // surface devices, or shows a window while the user removes the surface.
    void RunActions()
    {
        for (int i = 0; i < m_action_count; i++)
        {
            ButtonAction action = m_actions[i];
            MIDI_event_t event = {
                0,
                3,
                {(unsigned char)(0xbf - action.modifiers), (unsigned char)action.button},
            };
            if (action.command)
            {
                Main_OnCommand(action.command, 0);
            }
            else
            {
                kbd_OnMidiEvent(&event, -1);
            }
            if (std::find(g_mcu_list.begin(), g_mcu_list.end(), this) == g_mcu_list.end())
            {
                return; // deleted, so nothing may use it anymore
            }
        }
        m_action_count = 0;
    }

    void OnButton(int button, int velocity)
    {
        if (m_button_remap[button])
        {
            button = m_button_remap[button];
        }
        m_button_states[button] = velocity;
        bool isPressed = velocity >= 0x40;

        // Held controls need every press and release, whatever else they do.
        if (button >= 0x46 && button <= 0x49)
        {
            SetBit(&m_mackie_modifiers, button - 0x46, isPressed);
        }
        if (button >= 0x68 && button <= 0x70)
        {
            OnTouch(button - 0x68, isPressed);
        }
        if (button >= 0x60 && button <= 0x63 && !isPressed)
        {
            SetBit(&m_mackie_arrow_states, button - 0x60, false);
        }

        if (!isPressed && m_press_only_buttons[button])
        {
            return;
        }

        if (button < 0x68 || button > 0x70)
        {
            g_motors_follow_until = m_now + MOTOR_FOLLOW_SECONDS;
        }

        if (m_button_map[button])
        {
            AddAction(m_button_map[button], button);
        }
        else if (m_buttons_passthrough[button])
        {
            AddAction(0, button);
        }
        else if (m_is_default)
        {
            OnDefaultButton(button, isPressed);
        }
    }

    void OnDefaultButton(int button, bool isPressed)
    {
        bool isDoubleClick = false;
        if (isPressed)
        {
            isDoubleClick = button == m_button_last && m_now - m_button_last_time < DOUBLE_CLICK_SECONDS;
            m_button_last = button;
            m_button_last_time = m_now;
        }

        if (m_mode == MODE_PLUGIN && OnPluginButton(button))
        {
            return;
        }

        if (button <= 0x07)
        {
            OnPage(button);
        }
        else if (button <= 0x1f)
        {
            MediaTrack* tr = GetTrackFromID((button % STRIP_COUNT) + GetBankOffset());
            if (!tr)
            {
                return;
            }
            if (button <= 0x0f)
            {
                OnSolo(tr, isDoubleClick);
            }
            else if (button <= 0x17)
            {
                OnMute(tr);
            }
            else
            {
                OnChannelSelect(tr, isDoubleClick);
            }
        }
        else if (button == 0x28 || button == 0x29 || button == 0x2b)
        {
            OnModeSet(button - 0x28 + MODE_TRACK);
        }
        else if (button == 0x5b) // rewind
        {
            OnModeSet(MODE_SENDS);
        }
        else if (button == 0x5c) // forward
        {
            OnModeSet(MODE_PLUGIN);
        }
        else if (button == 0x2c || button == 0x5f) // eq and record
        {
            OnEqButton();
        }
        else if ((button >= 0x2e && button <= 0x31) || button == 0x54 || button == 0x55) // marker and nudge are for
                                                                                         // units without banks
        {
            OnBankChannel(button & 1);
        }
        else if (button == 0x32 || button == 0x5d) // flip and stop
        {
            OnFlip();
        }
        else if (button >= 0x60 && button <= 0x63)
        {
            SetBit(&m_mackie_arrow_states, button - 0x60, isPressed);
        }
    }

    void OnMIDIEvent(MIDI_event_t* evt)
    {
        if (m_is_default && m_mode == MODE_PLUGIN)
        {
            FollowReaper(); // something may have changed since the last event
        }
        int status = evt->midi_message[0];
        int data1 = evt->midi_message[1] & 0x7f;
        int data2 = evt->midi_message[2] & 0x7f;

        if (status == 0xf0)
        {
            OnMCUReset(evt);
        }
        else if ((status & 0xf0) == 0xe0)
        {
            OnFaderMove(status & 0xf, data1 | data2 << 7);
        }
        else if ((status & 0xf0) == 0xb0 && data1 >= 0x10 && data1 < 0x18)
        {
            OnRotaryEncoder(data1 - 0x10, data2);
        }
        else if ((status & 0xf0) == 0xb0 && data1 == 0x3c)
        {
            OnJogWheel(data2);
        }
        else if ((status & 0xf0) == 0x90)
        {
            OnButton(data1, data2);
        }
    }

    static bool CompareMCULiveOffset(const CSurf_MCULive* a, const CSurf_MCULive* b)
    {
        return a->m_offset_orig < b->m_offset_orig;
    }

    CSurf_MCULive(
        bool ismcuex,
        int offset,
        int size,
        int indev,
        int outdev,
        int cfgflags,
        int motorDelayMs,
        int* errStats
    )
    {
        m_cfg_flags = cfgflags;
        m_motor_delay_ms = motorDelayMs;
        m_is_mcuex = ismcuex;
        m_offset = offset;
        m_offset_orig = offset;
        m_size = size;
        m_midi_in_dev = indev;
        m_midi_out_dev = outdev;

        for (int i = 0; i < STRIP_COUNT; i++)
        {
            m_meter_db[i] = -2 * VU_BOTTOM;
        }
        memset(m_strip_lights, 0xff, sizeof(m_strip_lights));
        memset(&m_mapping, 0xff, sizeof(m_mapping));
        for (int i = 0; i < BUTTON_COUNT; i++)
        {
            // Marker, nudge, rewind, forward, stop and record, which are for live functions
            bool isReserved = i == 0x54 || i == 0x55 || (i >= 0x5b && i <= 0x5d) || i == 0x5f;
            m_buttons_passthrough[i] = i > 0x32 && !isReserved;
            m_press_only_buttons[i] = true;
        }

        m_inbox.reset(new MidiInbox());
        ClearInbox(m_inbox.get());

        // Waits only for ports that were just closed, so that a unit that is not
        // connected doesn't hold up REAPER.
        bool isReopening = time_precise() - g_ports_closed_time < PORT_RELEASE_MS / 1000.;
        bool areOpen = OpenPorts();
        for (int waitedMs = 0; !areOpen && isReopening && waitedMs < PORT_RELEASE_MS; waitedMs += PORT_RETRY_MS)
        {
            std::this_thread::sleep_for(std::chrono::milliseconds(PORT_RETRY_MS));
            areOpen = OpenPorts();
        }
        if (errStats)
        {
            if (m_midi_in_dev >= 0 && !m_midiin)
            {
                *errStats |= 1;
            }
            if (m_midi_out_dev >= 0 && !m_midiout)
            {
                *errStats |= 2;
            }
        }

        g_mcu_list.push_back(this);
        std::stable_sort(g_mcu_list.begin(), g_mcu_list.end(), CompareMCULiveOffset);
        g_mode_is_global = 1 << (MODE_TRACK - 1);
        g_split_point_idx = (int)g_mcu_list.size() - 1;

        MCUReset();
        for (CSurf_MCULive* mcu : g_mcu_list)
        {
            mcu->UpdateMasterFader();
        }

        if (m_midiin)
        {
            m_midiin->start();
        }
    }

    ~CSurf_MCULive()
    {
        ReadTouch();
        ShowEffect(nullptr, 0); // releases its parameters and closes its window
        ReleaseMasterParameter();
        MarkOwnTouch();
        g_mcu_list.erase(std::remove(g_mcu_list.begin(), g_mcu_list.end(), this), g_mcu_list.end());
        if (g_mcu_list.empty()) // new surfaces start without a split
        {
            g_is_split = 0;
            g_split_bank_offset = 0;
        }

        if (m_midiout)
        {
            m_midiout->BeginClosing();
        }
        if (m_midiout && AreMotorsOn())
        {
            const unsigned char data[] = {0x08, 0x00}; // reset MCU to stock!
            SendSysex(data, sizeof(data));
        }
        else if (m_midiout)
        {
            TurnOffLights(); // the reset moves the motors
        }
        CSurf_MCULive::CloseNoReset(); // not that of a derived class, which is already destroyed
    }

    const char* GetTypeString() override
    {
        return m_is_mcuex ? "MCULIVEEX" : "MCULIVE";
    }

    const char* GetDescString() override
    {
        snprintf(
            m_description,
            sizeof(m_description),
            m_is_mcuex ? __LOCALIZE_VERFMT("MCU Live Extender (dev %d,%d)", "csurf")
                       : __LOCALIZE_VERFMT("MCU Live (dev %d,%d)", "csurf"),
            m_midi_in_dev,
            m_midi_out_dev
        );
        return m_description;
    }

    const char* GetConfigString() override // string of configuration data
    {
        snprintf(
            m_configtmp,
            sizeof(m_configtmp),
            "%d %d %d %d %d %d",
            m_offset_orig,
            m_size,
            m_midi_in_dev,
            m_midi_out_dev,
            m_cfg_flags,
            m_motor_delay_ms
        );
        return m_configtmp;
    }

    void TurnOffLights()
    {
        for (int button = 0; button < 0x68; button++)
        {
            SendButton(button, 0);
        }
        SendButton(0x73, 0); // rude solo light
        for (int i = 0; i < STRIP_COUNT; i++)
        {
            Send(0xb0, 0x30 + i, 0);
        }
        UpdateMackieDisplay(0, "", DISPLAY_SIZE);
    }

    // Opens the ports that are not open yet. Returns whether all are.
    bool OpenPorts()
    {
        if (m_midi_in_dev >= 0 && !m_midiin)
        {
            m_midiin = CreateMIDIInput(m_midi_in_dev);
        }
        ThreadedMidiOutput::CloseLeftOpen(); // which can be this port
        if (m_midi_out_dev >= 0 && !m_midiout)
        {
            m_midiout = ThreadedMidiOutput::Create(CreateMIDIOutput(m_midi_out_dev, false, NULL));
        }
        return (m_midi_in_dev < 0 || m_midiin) && (m_midi_out_dev < 0 || m_midiout);
    }

    void CloseNoReset() override
    {
        if (m_midiin || m_midiout)
        {
            g_ports_closed_time = time_precise();
        }
        ThreadedMidiOutput::Close(std::move(m_midiout));
        if (m_midiin)
        {
            m_midiin->Destroy();
        }
        m_midiin = nullptr;
    }

    void RunOutput();
    void RunMasterMotor();
    void RunPluginStrips(EffectPlace effect);
    void RunStripTexts(EffectPlace effect);
    void WriteStripText(int row, int strip, const char* text, bool isStale);
    void RunTimeDisplay();
    void RunMeters();

    void ReadInput()
    {
        m_midiin->SwapBufsPrecise(0, m_now);
        MIDI_eventlist* list = m_midiin->GetReadBuf();
        MIDI_event_t* evt = nullptr;
        int position = 0;
        while ((evt = list->EnumItems(&position)))
        {
            AddToInbox(m_inbox.get(), evt->midi_message, evt->size, evt->frame_offset);
            OnMIDIEvent(evt);
        }
    }

    void Run() override
    {
        m_now = time_precise();

        ReadTouch();
        RememberTouch(); // the unit may show another effect after this
        ValidateOutputTrack();

        if (m_midiin)
        {
            ReadInput();
        }

        FollowReaper();
        RememberTouch();
        UpdateMasterFader(); // after all input, as the fader can be held and let go in between
        ReleaseParameters(false);
        if (!IsFaderTouched(MASTER_FADER, m_now))
        {
            ReleaseMasterParameter();
        }

        if (m_is_default)
        {
            if (m_now - m_frameupd_lastrun >= 1. / std::max(*g_host_config.surfaceRate, 1))
            {
                m_frameupd_lastrun = m_now;
                RunOutput();
            }

            if (m_mackie_arrow_states && m_now - m_arrow_lastrun >= ARROW_REPEAT_SECONDS)
            {
                m_arrow_lastrun = m_now;
                for (int i = 0; i < 4; i++)
                {
                    if (m_mackie_arrow_states & 1 << i)
                    {
                        CSurf_OnArrow(i, false);
                    }
                }
            }

            if (m_repos_faders && m_now >= m_fader_lastmove + FADER_REPOS_SECONDS)
            {
                m_repos_faders = false;
                ResetCachedVolPanStates();
                g_is_refresh_needed = true;
            }
        }

        if (m_is_output_lost && m_is_default && m_midiout && m_midiout->HasRoom())
        {
            m_is_output_lost = false;
            SendEverything();
            g_is_refresh_needed = true;
        }

        if (g_is_refresh_needed)
        {
            g_is_refresh_needed = false;
            g_motors_follow_until = m_now + MOTOR_FOLLOW_SECONDS;
            TrackList_UpdateAllExternalSurfaces();
        }

        RunMotors();
        MarkOwnTouch();
        RunActions();   // can delete this surface, so nothing may use it anymore
        MarkOwnTouch(); // uses only what all units share
    }

    void RunMotors()
    {
        if (!m_midiout || !m_is_default)
        {
            return;
        }
        bool isFollowing = m_now < g_motors_follow_until;
        for (int i = 0; i < FADER_COUNT; i++)
        {
            if (m_motor_due[i] && !m_fader_touchstate[i] && (isFollowing || m_now >= m_motor_due[i]))
            {
                SendMotor(i, m_motor_target[i]);
            }
        }
    }

    void SendMotor(int fader, int value)
    {
        m_vol_lastpos[fader] = value;
        m_motor_due[fader] = 0;
        SendFader(fader, value);
    }

    // Sends the motor there now, or once the value stays the same.
    void MoveMotor(int fader, int value)
    {
        if (!AreMotorsOn())
        {
            return;
        }
        int last = m_vol_lastpos[fader];
        if (last >= 0 && abs(value - last) < FADER_RESOLUTION)
        {
            m_motor_due[fader] = 0;
            return;
        }
        if (m_motor_delay_ms == 0 || (m_now < g_motors_follow_until && !m_fader_touchstate[fader]))
        {
            SendMotor(fader, value);
            return;
        }
        if (m_motor_due[fader] && m_motor_target[fader] == value)
        {
            return;
        }
        m_motor_target[fader] = value;
        m_motor_due[fader] = m_now + (m_motor_delay_ms / 1000.);
    }

    void SetTrackListChange() override
    {
        if (this == g_mcu_list.front()) // REAPER tells all surfaces before it goes on
        {
            ResolveOutputTrack();
        }
        m_searched_track = nullptr;
        if (!m_is_default)
        {
            return;
        }
        m_is_value_display_stale = true;
        if (m_mode == MODE_PLUGIN)
        {
            // Sends everything again, as a script or a reset may have changed it.
            memset(m_pan_lastpos, 0xff, sizeof(m_pan_lastpos));
            memset(m_strip_lights, 0xff, sizeof(m_strip_lights));
            ShowPage();
            return;
        }

        for (int x = 0; x < STRIP_COUNT; x++)
        {
            if (GetTrackFromID(x + GetBankOffset()))
            {
                continue;
            }

            // clear item
            UpdateMackieDisplay(x * STRIP_TEXT_SIZE, "", STRIP_TEXT_SIZE);
            if (!m_midiout)
            {
                continue;
            }
            m_pan_lastpos[x] = -1;
            MoveMotor(x, IsFlipped() ? panToInt14(0.0) : volToInt14(0.0));
            SendEncoder(x, IsFlipped() ? volToChar(0.0) : panToChar(0.0));
            SendButton(0x08 + x, 0); // reset solo
            SendButton(0x10 + x, 0); // reset mute
            SendButton(0x18 + x, 0); // reset selected
            SetMeterMode(x);
        }
    }

    void SetSurfaceVolume(MediaTrack* trackid, double volume) override
    {
        if (!m_is_default || !m_midiout)
        {
            return;
        }

        int id = GetStripIndex(trackid);
        if (id >= 0 && id < STRIP_COUNT)
        {
            ShowVolume(id, m_mode == MODE_SENDS ? GetSendValue(trackid, "D_VOL", 0.0) : volume);
        }

        // The output track can be on a strip and on the master fader.
        if (IsOnMasterFader(trackid) && !IsFlipped())
        {
            MoveMotor(MASTER_FADER, volToInt14(volume));
        }
    }

    void ShowVolume(int strip, double volume)
    {
        if (IsFlipped())
        {
            SendEncoder(strip, volToChar(volume));
        }
        else
        {
            MoveMotor(strip, volToInt14(volume));
        }
    }

    void SetSurfacePan(MediaTrack* trackid, double pan) override
    {
        if (!m_is_default || !m_midiout)
        {
            return;
        }
        int id = GetStripIndex(trackid);
        if (id >= 0 && id < STRIP_COUNT)
        {
            ShowPan(id, m_mode == MODE_SENDS ? GetSendValue(trackid, "D_PAN", 0.0) : pan);
        }
        if (IsOnMasterFader(trackid))
        {
            ShowPan(MASTER_FADER, pan);
        }
    }

    void ShowPan(int id, double pan)
    {
        // The faders have more steps than the encoder rings.
        int value = IsFlipped() ? panToInt14(pan) : panToChar(pan);
        if (m_pan_lastpos[id] == value)
        {
            return;
        }
        m_pan_lastpos[id] = value;
        if (IsFlipped())
        {
            MoveMotor(id, value);
        }
        else if (id < STRIP_COUNT)
        {
            SendEncoder(id, value);
        }
    }

    void SetSurfaceMute(MediaTrack* trackid, bool mute) override
    {
        if (!m_is_default || !m_midiout)
        {
            return;
        }
        int id = GetStripIndex(trackid);
        if (id < 0 || id >= STRIP_COUNT)
        {
            return;
        }
        if (m_mode == MODE_SENDS)
        {
            mute = GetSendValue(trackid, "B_MUTE", 1.0) != 0;
        }
        SendButton(0x10 + id, mute ? 0x7f : 0);
    }

    void SetSurfaceSelected(MediaTrack* trackid, bool selected) override
    {
        if (!m_is_default || !m_midiout)
        {
            return;
        }
        int id = GetStripIndex(trackid);
        if (id >= 0 && id < STRIP_COUNT)
        {
            SendButton(0x18 + id, selected ? 0x7f : 0);
        }
    }

    void SetSurfaceSolo(MediaTrack* trackid, bool solo) override
    {
        if (!m_is_default || !m_midiout)
        {
            return;
        }
        int id = GetStripIndex(trackid);
        if (id == MASTER_FADER)
        {
            // Hmm, seems to call this with id 8 to tell if any
            // tracks are soloed.
            SendButton(0x73, solo ? 1 : 0);    // rude solo light
            SendButton(0x5a, solo ? 0x7f : 0); // solo button led
        }
        else if (id >= 0)
        {
            SendButton(0x08 + id, solo ? 1 : 0); // blink
        }
    }

    void SetTrackTitle(MediaTrack* trackid, const char* title) override
    {
        if (!g_output_track && IsOutputTrackName(title))
        {
            ResolveOutputTrack();
        }

        if (!m_is_default)
        {
            return;
        }
        int id = GetStripIndex(trackid);
        if (id < 0 || id >= STRIP_COUNT)
        {
            return;
        }

        // the last character separates the strips
        char text[32] = "";
        if (!CopyDisplayText(text, title, STRIP_TEXT_SIZE - 1))
        {
            snprintf(text, sizeof(text), "  %02d", CSurf_TrackToID(trackid, true));
        }
        UpdateMackieDisplay(id * STRIP_TEXT_SIZE, text, STRIP_TEXT_SIZE);
    }

    // REAPER writes automation of the volume or pan of a track that is touched. The
    // controls of a script, of sends and of effects don't touch any.
    bool GetTouchState(MediaTrack* trackid, int isPan) override
    {
        if (!m_is_default || (isPan != 0 && isPan != 1))
        {
            return false;
        }

        double now = time_precise();
        bool isOnFader = IsFlipped() == (isPan != 0);
        if (isOnFader && IsTouchedFor(CONTROL_FADER, MASTER_FADER, trackid, isPan, now) && IsOnMasterFader(trackid))
        {
            return true;
        }

        int id = GetStripIndex(trackid);
        if (m_mode == MODE_SENDS || id < 0 || id >= STRIP_COUNT)
        {
            return false;
        }
        return IsTouchedFor(isOnFader ? CONTROL_FADER : CONTROL_ENCODER, id, trackid, isPan, now);
    }

    // A control that counts as touched because it was moved can have got another
    // track or value since then.
    bool IsTouchedFor(int control, int strip, MediaTrack* track, bool isPan, double now) const
    {
        bool isTouched = control == CONTROL_FADER ? IsFaderTouched(strip, now) : IsEncoderTouched(strip, now);
        if (!isTouched || (control == CONTROL_FADER && HasTouchState(strip)))
        {
            return isTouched;
        }
        return m_moved_tracks[control][strip] == track
            && m_moved_types[control][strip] == (isPan ? TARGET_PAN : TARGET_VOLUME);
    }

    // The value can differ from the position, as a switch is only on or off, so the
    // motor waits until the fader has been still for a moment.
    bool IsFaderStill(int fader) const
    {
        return !m_fader_touchstate[fader] && m_now - m_fader_lasttouch[fader] >= FADER_REPOS_SECONDS;
    }

    // Whether the unit tells when a finger is on the fader
    bool HasTouchState(int fader) const
    {
        return m_fader_has_sensor[fader] || (m_cfg_flags & CONFIG_FLAG_FADER_TOUCH_MODE);
    }

    bool IsEncoderTouched(int encoder, double now) const
    {
        return m_pan_lasttouch[encoder] != 0 && now - m_pan_lasttouch[encoder] < FAKE_TOUCH_SECONDS;
    }

    // REAPER writes automation for a touched fader, also when it doesn't move, so
    // with the motors off only one that has taken over its value counts.
    bool IsFaderTouched(int fader, double now) const
    {
        if (!AreMotorsOn())
        {
            ValidateOutputTrack(); // REAPER can ask before the next Run()
            if (!m_is_picked_up[fader] || !IsInControl(fader, m_known_pos[fader], m_known_pos[fader]))
            {
                return false;
            }
        }
        return IsFaderHeld(fader, now);
    }

    // Whether a finger is on the fader. Without a touch sensor, that is for a while after
    // a move.
    bool IsFaderHeld(int fader, double now) const
    {
        if (HasTouchState(fader))
        {
            return m_fader_touchstate[fader];
        }
        return m_fader_lasttouch[fader] != 0 && now - m_fader_lasttouch[fader] < FAKE_TOUCH_SECONDS;
    }

    void ResetCachedVolPanStates() override
    {
        memset(m_vol_lastpos, 0xff, sizeof(m_vol_lastpos));
        memset(m_pan_lastpos, 0xff, sizeof(m_pan_lastpos));
    }

    // Number of faders on one side of a split, or on all units without a split
    static int GetBankSize(bool isSplit)
    {
        int size = STRIP_COUNT;
        for (const CSurf_MCULive* mcu : g_mcu_list)
        {
            if (mcu->m_is_split == isSplit)
            {
                size = std::max(size, mcu->m_offset + STRIP_COUNT);
            }
        }
        return size;
    }

    // The first track of one side of a split, from 0
    static int GetBank(bool isSplit)
    {
        return isSplit ? g_split_bank_offset : g_allmcus_bank_offset;
    }

    static void SetBank(bool isSplit, int offset)
    {
        (isSplit ? g_split_bank_offset : g_allmcus_bank_offset) = offset;
        g_is_refresh_needed = true;

        for (CSurf_MCULive* mcu : g_mcu_list)
        {
            if (mcu->m_is_split == isSplit)
            {
                mcu->ShowPage();
            }
        }
    }

    // The page buttons of the tracks continue from one unit to the next, so the
    // current page can be on another unit. In plug-in mode each unit has its own
    // pages.
    void ShowPage()
    {
        if (!m_midiout || !m_is_default)
        {
            return;
        }
        int offset = GetBank(m_is_split);
        int page = (offset / GetBankSize(m_is_split)) - m_offset;
        if (m_mode == MODE_PLUGIN)
        {
            page = m_parameter_page;
            offset = IsEqShown() ? page : page * STRIP_COUNT;
        }
        if (m_page >= 0)
        {
            SendButton(m_page, 0);
        }
        m_page = page >= 0 && page < STRIP_COUNT ? page : -1;
        if (m_page >= 0)
        {
            SendButton(m_page, 0x7f);
        }
        if (!m_is_mcuex)
        {
            SendBankNumber(offset);
        }
    }

    // Shows the page whatever the page buttons show now.
    void ResetPage()
    {
        if (!m_midiout || !m_is_default)
        {
            return;
        }
        for (int button = 0; button < STRIP_COUNT; button++)
        {
            SendButton(button, 0);
        }
        m_page = -1;
        ShowPage();
    }

    void OnBankChannel(bool isIncrease) const
    {
        int offset = GetBank(m_is_split);
        int bankSize = GetBankSize(m_is_split);
        if (isIncrease)
        {
            if (offset + bankSize < CSurf_NumTracks(true))
            {
                SetBank(m_is_split, offset + bankSize);
            }
        }
        else if (offset > 0)
        {
            SetBank(m_is_split, std::max(offset - bankSize, 0));
        }
    }

    // !! rec buttons as page navigatores !!
    void OnPage(int button) const
    {
        int offset = GetBank(m_is_split);
        int newOffset = (m_offset + button) * GetBankSize(m_is_split);
        if (newOffset != offset)
        {
            SetBank(m_is_split, newOffset);
        }
    }

    void OnTrackSelection(MediaTrack* trackid) override
    {
        if (!m_is_default)
        {
            return;
        }

        int position = CSurf_TrackToID(trackid, true) - 1;
        int bankSize = GetBankSize(false);
        if (position >= 0 && (position < g_allmcus_bank_offset || position >= g_allmcus_bank_offset + bankSize))
        {
            SetBank(false, position - (position % bankSize));
        }
        RefreshSends();
    }

    int Extended(int call, void* parm1, void* parm2, void* parm3) override
    {
        if (call == CSURF_EXT_MIDI_DEVICE_REMAP)
        {
            int* device = parm1 ? &m_midi_out_dev : &m_midi_in_dev;
            if (*device != (int)(INT_PTR)parm2)
            {
                return 0;
            }
            *device = (int)(INT_PTR)parm3;
            return 1;
        }

        if (call == CSURF_EXT_SETFXCHANGE)
        {
            m_searched_track = nullptr;
        }

        if (m_mode != MODE_SENDS || !m_is_default || !m_midiout)
        {
            return 0;
        }
        if (call != CSURF_EXT_SETSENDVOLUME && call != CSURF_EXT_SETSENDPAN)
        {
            return 0;
        }

        MediaTrack* track = (MediaTrack*)parm1;
        int strip = GetStripIndex(track);
        if (strip < 0 || strip >= STRIP_COUNT)
        {
            return 0;
        }
        int idx = GetSendIndex(track, GetSelectedTrack(0, 0));
        if (idx < 0 || *(int*)parm2 != GetSurfaceSendIndex(track, idx))
        {
            return 0;
        }
        if (call == CSURF_EXT_SETSENDVOLUME)
        {
            ShowVolume(strip, *(double*)parm3);
        }
        else
        {
            ShowPan(strip, *(double*)parm3);
        }
        return 0;
    }

    // Lets the meter fall for the time since its last update.
    void DecayMeter(int strip, double now)
    {
        if (m_meter_time[strip])
        {
            m_meter_db[strip] -= VU_BOTTOM * (now - m_meter_time[strip]) / VU_FALL_SECONDS;
        }
        m_meter_db[strip] = std::max(m_meter_db[strip], -2.0 * VU_BOTTOM);
        m_meter_time[strip] = now;
    }

    bool SendMeter(int strip, int level)
    {
        return Send(0xd0, strip << 4 | level, 0);
    }
};

#define PARM_COUNT 6

static void parseParms(const char* str, int parms[PARM_COUNT])
{
    parms[0] = 0;
    parms[1] = DEFAULT_SIZE;
    parms[2] = parms[3] = -1;
    parms[4] = 0;
    parms[5] = MOTOR_DELAY_DEFAULT_MS;

    const char* p = str;
    if (p)
    {
        int x = 0;
        while (x < PARM_COUNT)
        {
            while (*p == ' ')
            {
                p++;
            }
            if ((*p < '0' || *p > '9') && *p != '-')
            {
                break;
            }
            parms[x++] = (int)strtol(p, nullptr, 10);
            while (*p && *p != ' ')
            {
                p++;
            }
        }
    }
    parms[0] = std::max(parms[0], 0);
    parms[5] = std::min(std::max(parms[5], 0), MOTOR_DELAY_MAX_MS);
}

void CSurf_MCULive::RunOutput()
{
    EffectPlace effect = FindShownEffect();
    RunStripTexts(effect);
    if (!m_midiout)
    {
        return;
    }
    if (!m_is_mcuex)
    {
        RunTimeDisplay();
    }
    RunMasterMotor();
    if (m_mode == MODE_PLUGIN)
    {
        RunPluginStrips(effect);
    }
    else
    {
        RunMeters();
    }
}

// REAPER reports the changes of the master volume, but not all of a parameter.
void CSurf_MCULive::RunMasterMotor()
{
    if (HasMasterMotor() && m_master_control != MASTER_VOLUME && IsFaderStill(MASTER_FADER))
    {
        MoveMotor(MASTER_FADER, GetMasterPos());
    }
}

// Sends what has changed. REAPER doesn't report every change of an effect, such
// as when it goes offline, so this asks for all values.
void CSurf_MCULive::RunPluginStrips(EffectPlace effect)
{
    int count = effect.index < 0 ? 0 : TrackFX_GetCount(m_effect_track);
    int unusedPos = m_equalizer.bandCount > 0 ? normalizedToInt14(0.5) : 0; // 0 dB for a band, or down
    for (int i = 0; i < STRIP_COUNT; i++)
    {
        if (IsFaderStill(i))
        {
            Target target = GetTarget(CONTROL_FADER, i, effect);
            int pos = GetTargetPos(&target);
            MoveMotor(i, pos < 0 ? unusedPos : pos);
        }

        Target target = GetTarget(CONTROL_ENCODER, i, effect);
        double value = 0;
        int ring = GetTargetValue(&target, &value) ? (int)lround(std::min(std::max(value, 0.0), 1.0) * 127) : 0;
        if (m_pan_lastpos[i] != ring)
        {
            m_pan_lastpos[i] = ring;
            SendEncoder(i, ring);
        }

        bool isOff = i < count && !TrackFX_GetEnabled(m_effect_track, i);
        int lights[3] = {0, isOff ? 0x7f : 0, i == effect.index ? 0x7f : 0}; // solo, mute and select
        for (int k = 0; k < 3; k++)
        {
            int light = (k * STRIP_COUNT) + i;
            if (m_strip_lights[light] == lights[k])
            {
                continue;
            }
            m_strip_lights[light] = lights[k];
            SendButton(0x08 + light, lights[k]);
        }
    }
}

// Writes the values on the V-Pots to the second row, right after the track
// names or when they have changed, and in plug-in mode the parameter names to
// the first row. Text that a script wrote there stays until then.
void CSurf_MCULive::RunStripTexts(EffectPlace effect)
{
    bool isStale = m_is_value_display_stale;
    if (!isStale && m_now - m_value_display_lastrun < VALUE_DISPLAY_SECONDS)
    {
        return;
    }
    m_value_display_lastrun = m_now;
    m_is_value_display_stale = false;

    if (m_eq_missing_track)
    {
        char message[DISPLAY_ROW_SIZE] = "";
        snprintf(message, sizeof(message), "%s is not installed", GetEqKindName(GetEqToInsert(m_cfg_flags)));
        if (isStale)
        {
            UpdateMackieDisplay(0, message, DISPLAY_SIZE);
        }
        return;
    }

    char names[STRIP_COUNT][TEXT_SIZE] = {};
    for (int i = 0; i < STRIP_COUNT; i++)
    {
        Target target = GetTarget(CONTROL_ENCODER, i, effect);
        char text[VALUE_TEXT_SIZE] = "";
        GetTargetText(&target, text);
        WriteStripText(1, i, text, isStale);
        GetTargetName(&target, names[i]);
    }
    if (m_mode != MODE_PLUGIN)
    {
        return;
    }
    int sharedSize = IsEqShown() ? 0 : GetSharedWordsSize(names);
    for (int i = 0; i < STRIP_COUNT; i++)
    {
        WriteStripText(0, i, names[i][0] ? names[i] + sharedSize : "", isStale);
    }
}

void CSurf_MCULive::WriteStripText(int row, int strip, const char* text, bool isStale)
{
    // the last character separates the strips
    char shown[STRIP_TEXT_SIZE] = "";
    CopyDisplayText(shown, text, STRIP_TEXT_SIZE - 1);
    if (!isStale && !strcmp(shown, m_strip_texts[row][strip]))
    {
        return;
    }
    memcpy(m_strip_texts[row][strip], shown, sizeof(shown));
    UpdateMackieDisplay((row * DISPLAY_ROW_SIZE) + (strip * STRIP_TEXT_SIZE), shown, STRIP_TEXT_SIZE);
}

// Puts the sign of a negative number before its first digit, if there is room.
static void AddMinus(unsigned char display[10])
{
    int first = 0;
    while (first < 10 && !display[first])
    {
        first++;
    }
    if (first > 0)
    {
        display[first - 1] = '-';
    }
}

// Fills the display from the right.
static void AlignTimeText(unsigned char display[10], const char* text)
{
    int length = (int)strlen(text);
    for (int i = 0; i < 10 && i < length; i++)
    {
        display[9 - i] = text[length - 1 - i];
    }
}

void CSurf_MCULive::RunTimeDisplay()
{
    double pp = (GetPlayState() & 1) ? GetPlayPosition() : GetCursorPosition();
    char buf[TEXT_SIZE] = "";
    unsigned char bla[10] = {};

    int* tmodeptr = (int*)projectconfig_var_addr(NULL, g_host_config.timeMode2);
    if (!tmodeptr || *tmodeptr < 0)
    {
        tmodeptr = (int*)projectconfig_var_addr(NULL, g_host_config.timeMode);
    }
    int tmode = tmodeptr ? *tmodeptr & 0xff : 0;

    if (tmode == 3 || tmode == 0)
    {
        double* toptr = (double*)projectconfig_var_addr(NULL, g_host_config.timeOffset);
        if (toptr)
        {
            pp += *toptr;
        }
    }

    if (tmode == 3) // seconds
    {
        double seconds = fabs(pp);
        snprintf(buf, sizeof(buf), "%d %02d", (int)seconds, ((int)(seconds * 100.0)) % 100);
        AlignTimeText(bla, buf);
        if (pp < 0)
        {
            AddMinus(bla);
        }
    }
    else if (tmode == 4) // samples
    {
        format_timestr_pos(pp, buf, sizeof(buf), 4);
        AlignTimeText(bla, buf);
    }
    else if (tmode == 5 || tmode == 8) // frames
    {
        format_timestr_pos(pp, buf, sizeof(buf), tmode);
        char* p = buf;
        char* op = buf;
        int ccnt = 0;
        while (*p)
        {
            if (*p == ':')
            {
                ccnt++;
                if (tmode == 5 && ccnt != 3)
                {
                    p++;
                    continue;
                }
                *p = ' ';
            }

            *op++ = *p++;
        }
        *op = 0;
        AlignTimeText(bla, buf);
    }
    else if (tmode > 0)
    {
        int num_measures = 0;
        double beats = TimeMap2_timeToBeats(NULL, pp, &num_measures, NULL, NULL, NULL) + 0.000000000001;
        double nbeats = floor(beats);

        beats -= nbeats;

        int fracbeats = (int)(1000.0 * beats);

        int* measptr = (int*)projectconfig_var_addr(NULL, g_host_config.measureOffset);
        int measure = num_measures + 1 + (measptr ? *measptr : 0);
        int nm = abs(measure);
        if (nm >= 100)
        {
            bla[0] = '0' + ((nm / 100) % 10); // bars hund
        }
        if (nm >= 10)
        {
            bla[1] = '0' + ((nm / 10) % 10); // barstens
        }
        bla[2] = '0' + (nm % 10); // bars
        if (measure < 0)
        {
            AddMinus(bla);
        }

        int nb = (int)nbeats + 1;
        if (nb >= 10)
        {
            bla[3] = '0' + ((nb / 10) % 10); // beats tens
        }
        bla[4] = '0' + (nb % 10); // beats

        bla[7] = '0' + ((fracbeats / 100) % 10);
        bla[8] = '0' + ((fracbeats / 10) % 10);
        bla[9] = '0' + (fracbeats % 10); // frames
    }
    else
    {
        double seconds = fabs(pp);
        int ipp = (int)seconds;
        int fr = (int)((seconds - ipp) * 1000.0);

        if (ipp >= 360000)
        {
            bla[0] = '0' + ((ipp / 360000) % 10); // hours hundreds
        }
        if (ipp >= 36000)
        {
            bla[1] = '0' + ((ipp / 36000) % 10); // hours tens
        }
        if (ipp >= 3600)
        {
            bla[2] = '0' + ((ipp / 3600) % 10); // hours
        }

        bla[3] = '0' + ((ipp / 600) % 6); // min tens
        bla[4] = '0' + ((ipp / 60) % 10); // min
        bla[5] = '0' + ((ipp / 10) % 6);  // sec tens
        bla[6] = '0' + (ipp % 10);        // sec
        bla[7] = '0' + ((fr / 100) % 10);
        bla[8] = '0' + ((fr / 10) % 10);
        bla[9] = '0' + (fr % 10); // frames
        if (pp < 0)
        {
            AddMinus(bla);
        }
    }

    if (m_mackie_lasttime_mode != tmode)
    {
        m_mackie_lasttime_mode = tmode;
        SendButton(0x71, tmode == 5 ? 0x7F : 0);             // set smpte light
        SendButton(0x72, tmode > 0 && tmode < 3 ? 0x7F : 0); // set beats light
    }

    bool force = m_now > m_time_display_refresh;
    if (force)
    {
        m_time_display_refresh = m_now + TIME_DISPLAY_REFRESH_SECONDS;
    }
    for (int x = 0; x < (int)sizeof(bla); x++)
    {
        int idx = (int)sizeof(bla) - x - 1;
        if (bla[idx] != m_mackie_lasttime[idx] || force)
        {
            Send(0xB0, 0x40 + x, bla[idx]);
            m_mackie_lasttime[idx] = bla[idx];
        }
    }

    int* mp = (int*)projectconfig_var_addr(NULL, g_host_config.metronome);
    int lmp = mp ? (*mp & 1) : 0;
    if (m_last_miscstate != lmp)
    {
        m_last_miscstate = lmp;
        SendButton(0x59, lmp ? 0x7f : 0); // click (metronome) indicator
    }
}

void CSurf_MCULive::RunMeters()
{
    for (int x = 0; x < STRIP_COUNT; x++)
    {
        DecayMeter(x, m_now);
        MediaTrack* t = GetTrackFromID(x + GetBankOffset());
        if (!t)
        {
            continue;
        }
        // Not above the meter, as a plug-in with an error can have an infinite peak, which
        // would never fall. Such a peak can also be no number, which is not >= anything.
        double db = std::min(VAL2DB((Track_GetPeakInfo(t, 0) + Track_GetPeakInfo(t, 1)) * 0.5), 0.);
        if (!(db >= m_meter_db[x])) // the unit lets its meters fall by itself
        {
            continue;
        }
        m_meter_db[x] = db;
        SendMeter(x, dbToMeterLevel(db));
    }
}

static IReaperControlSurface* createFunc(const char* type_string, const char* configString, int* errStats)
{
    int parms[PARM_COUNT];
    parseParms(configString, parms);
    return new CSurf_MCULive(
        !strcmp(type_string, "MCULIVEEX"),
        parms[0],
        parms[1],
        parms[2],
        parms[3],
        parms[4],
        parms[5],
        errStats
    );
}

// Fills a combo box with "None" and the MIDI devices.
static void FillDeviceList(HWND hwndDlg, int control, int count, bool (*getName)(int, char*, int), int selected)
{
    WDL_UTF8_HookComboBox(GetDlgItem(hwndDlg, control));
    int item = SendDlgItemMessage(hwndDlg, control, CB_ADDSTRING, 0, (LPARAM)__LOCALIZE("None", "csurf"));
    SendDlgItemMessage(hwndDlg, control, CB_SETITEMDATA, item, -1);
    for (int i = 0; i < count; i++)
    {
        char name[TEXT_SIZE] = "";
        if (!getName(i, name, sizeof(name)))
        {
            continue;
        }
        item = SendDlgItemMessage(hwndDlg, control, CB_ADDSTRING, 0, (LPARAM)name);
        SendDlgItemMessage(hwndDlg, control, CB_SETITEMDATA, item, i);
        if (i == selected)
        {
            SendDlgItemMessage(hwndDlg, control, CB_SETCURSEL, item, 0);
        }
    }
}

static int GetSelectedDevice(HWND hwndDlg, int control)
{
    int item = SendDlgItemMessage(hwndDlg, control, CB_GETCURSEL, 0, 0);
    if (item == CB_ERR)
    {
        return -1;
    }
    return SendDlgItemMessage(hwndDlg, control, CB_GETITEMDATA, item, 0);
}

static WDL_DLGRET dlgProc(HWND hwndDlg, UINT uMsg, WPARAM wParam, LPARAM lParam)
{
    switch (uMsg)
    {
    case WM_INITDIALOG:
    {
        int parms[PARM_COUNT];
        parseParms((const char*)lParam, parms); // NOLINT(performance-no-int-to-ptr): Windows passes it so
        FillDeviceList(hwndDlg, IDC_COMBO2, GetNumMIDIInputs(), GetMIDIInputName, parms[2]);
        FillDeviceList(hwndDlg, IDC_COMBO3, GetNumMIDIOutputs(), GetMIDIOutputName, parms[3]);
        SetDlgItemInt(hwndDlg, IDC_EDIT1, parms[0], TRUE);
        SetDlgItemInt(hwndDlg, IDC_EDIT2, parms[5], FALSE);
        if (parms[4] & CONFIG_FLAG_FADER_TOUCH_MODE)
        {
            CheckDlgButton(hwndDlg, IDC_CHECK1, BST_CHECKED);
        }
        if (!(parms[4] & CONFIG_FLAG_MOTORS_OFF))
        {
            CheckDlgButton(hwndDlg, IDC_CHECK2, BST_CHECKED);
        }
        if (parms[4] & CONFIG_FLAG_EFFECT_WINDOW)
        {
            CheckDlgButton(hwndDlg, IDC_CHECK3, BST_CHECKED);
        }
        if (!(parms[4] & CONFIG_FLAG_FOLLOW_OFF))
        {
            CheckDlgButton(hwndDlg, IDC_CHECK4, BST_CHECKED);
        }
        if (parms[4] & CONFIG_FLAG_LAST_TOUCHED)
        {
            CheckDlgButton(hwndDlg, IDC_CHECK5, BST_CHECKED);
        }
        for (int kind = EQ_REAEQ; kind < EQ_KIND_COUNT; kind++)
        {
            SendDlgItemMessage(hwndDlg, IDC_COMBO4, CB_ADDSTRING, 0, (LPARAM)GetEqKindName(kind));
        }
        SendDlgItemMessage(hwndDlg, IDC_COMBO4, CB_SETCURSEL, GetEqToInsert(parms[4]) - EQ_REAEQ, 0);
    }
    break;
    case WM_USER + 1024:
        if (wParam > 1 && lParam)
        {
            BOOL isOffset = FALSE;
            BOOL isDelay = FALSE;
            int offset = GetDlgItemInt(hwndDlg, IDC_EDIT1, &isOffset, TRUE);
            int delay = GetDlgItemInt(hwndDlg, IDC_EDIT2, &isDelay, FALSE);
            int cflags = 0;
            if (IsDlgButtonChecked(hwndDlg, IDC_CHECK1))
            {
                cflags |= CONFIG_FLAG_FADER_TOUCH_MODE;
            }
            if (!IsDlgButtonChecked(hwndDlg, IDC_CHECK2))
            {
                cflags |= CONFIG_FLAG_MOTORS_OFF;
            }
            if (IsDlgButtonChecked(hwndDlg, IDC_CHECK3))
            {
                cflags |= CONFIG_FLAG_EFFECT_WINDOW;
            }
            if (!IsDlgButtonChecked(hwndDlg, IDC_CHECK4))
            {
                cflags |= CONFIG_FLAG_FOLLOW_OFF;
            }
            if (IsDlgButtonChecked(hwndDlg, IDC_CHECK5))
            {
                cflags |= CONFIG_FLAG_LAST_TOUCHED;
            }
            int eq = SendDlgItemMessage(hwndDlg, IDC_COMBO4, CB_GETCURSEL, 0, 0);
            if (eq != CB_ERR)
            {
                cflags |= eq << CONFIG_EQ_SHIFT;
            }
            snprintf(
                (char*)lParam, // NOLINT(performance-no-int-to-ptr): Windows passes it so
                wParam,
                "%d %d %d %d %d %d",
                isOffset ? std::max(offset, 0) : 0,
                DEFAULT_SIZE,
                GetSelectedDevice(hwndDlg, IDC_COMBO2),
                GetSelectedDevice(hwndDlg, IDC_COMBO3),
                cflags,
                isDelay ? std::min(std::max(delay, 0), MOTOR_DELAY_MAX_MS) : MOTOR_DELAY_DEFAULT_MS
            );
        }
        break;
    default:
        break;
    }
    return 0;
}

static HWND configFunc(const char*, HWND parent, const char* initConfigString)
{
    return CreateDialogParam(g_hInst, MAKEINTRESOURCE(IDD_SURFACEEDIT_MCU1), parent, dlgProc, (LPARAM)initConfigString);
}

reaper_csurf_reg_t csurf_mcu_reg = {
    "MCULIVE",
    // !WANT_LOCALIZE_STRINGS_BEGIN:csurf_type
    "MCU Live",
    // !WANT_LOCALIZE_STRINGS_END
    createFunc,
    configFunc,
};
reaper_csurf_reg_t csurf_mcuex_reg = {
    "MCULIVEEX",
    // !WANT_LOCALIZE_STRINGS_BEGIN:csurf_type
    "MCU Live Extender",
    // !WANT_LOCALIZE_STRINGS_END
    createFunc,
    configFunc,
};

// The functions below are the ReaScript API. Scripts can pass any value, so
// each function checks its arguments.

static CSurf_MCULive* GetSurface(int device)
{
    if (device < 0 || device >= (int)g_mcu_list.size())
    {
        return nullptr;
    }
    return g_mcu_list[device];
}

static CSurf_MCULive* GetSurfaceWithOutput(int device)
{
    CSurf_MCULive* mcu = GetSurface(device);
    return mcu && mcu->m_midiout ? mcu : nullptr;
}

static bool IsInRange(int value, int count)
{
    return value >= 0 && value < count;
}

// False also for NaN
static bool IsPart(double value)
{
    return value >= 0 && value <= 1;
}

static const char* defstring_Map =
    "int\0int,int,int,bool\0"
    "device,button,command_id,isRemap\0"
    "Maps MCU Live device# button# to REAPER command ID. E.g. "
    "reaper.MCULive_Map(0, 0x5b, 40340, false) maps MCU Rewind to \"Track: Unsolo all "
    "tracks\". " //
    "Or remap button to another button if your MCU button layout doesnt play "
    "nicely with default MCULive mappings. "
    "By default 0x00 .. 0x29, 0x2b, 0x2c, 0x2e .. 0x32, 0x54, 0x55, 0x5b .. "
    "0x5d and 0x5f are in use. A command "
    "replaces the default function of a button, and command 0 brings it back. "
    "Button numbers are second column (prefixed with 0x) e.g. '90 5e' 0x5e for "
    "'transport : play', roughly. \n"
    "\n"
    "mcu documentation: \n"
    "mcu=>pc: \n"
    "  the mcu seems to send, when it boots (or is reset) f0 00 00 66 14 01 58 "
    "59 5a 57 18 61 05 57 18 61 05 f7 \n"
    "  ex vv vv    :   volume fader move, x=0..7, 8=master, vv vv is int14 \n"
    "  b0 1x vv    :   pan fader move, x=0..7, vv has 40 set if negative, low "
    "bits 0-31 are move amount \n"
    "  b0 3c vv    :   jog wheel move, 01 or 41 \n"
    "  to the extent the buttons below have leds, you can set them by sending "
    "these messages, with 7f for on, 1 for blink, 0 for off. \n"
    "  90 0x vv    :   rec arm push x=0..7 (vv:..) \n"
    "  90 0x vv    :   solo push x=8..f (vv:..) \n"
    "  90 1x vv    :   mute push x=0..7 (vv:..) \n"
    "  90 1x vv    :   selected push x=8..f (vv:..) \n"
    "  90 2x vv    :   pan knob push, x=0..7 (vv:..) \n"
    "  90 28 vv    :   assignment track \n"
    "  90 29 vv    :   assignment send \n"
    "  90 2a vv    :   assignment pan/surround \n"
    "  90 2b vv    :   assignment plug-in \n"
    "  90 2c vv    :   assignment eq \n"
    "  90 2d vv    :   assignment instrument \n"
    "  90 2e vv    :   bank left button (vv: 00=release, 7f=push) \n"
    "  90 2f vv    :   bank right button (vv: ..) \n"
    "  90 30 vv    :   channel left button (vv:..) \n"
    "  90 31 vv    :   channel right button (vv:..) \n"
    "  90 32 vv    :   flip button \n"
    "  90 33 vv    :   global view button \n"
    "  90 34 vv    :   name/value display button \n"
    "  90 35 vv    :   smpte/beats mode switch (vv:..) \n"
    "  90 36 vv    :   f1 \n"
    "  90 37 vv    :   f2 \n"
    "  90 38 vv    :   f3 \n"
    "  90 39 vv    :   f4 \n"
    "  90 3a vv    :   f5 \n"
    "  90 3b vv    :   f6 \n"
    "  90 3c vv    :   f7 \n"
    "  90 3d vv    :   f8 \n"
    "  90 3e vv    :   global view : midi tracks \n"
    "  90 3f vv    :   global view : inputs \n"
    "  90 40 vv    :   global view : audio tracks \n"
    "  90 41 vv    :   global view : audio instrument \n"
    "  90 42 vv    :   global view : aux \n"
    "  90 43 vv    :   global view : busses \n"
    "  90 44 vv    :   global view : outputs \n"
    "  90 45 vv    :   global view : user \n"
    "  90 46 vv    :   shift modifier (vv:..) \n"
    "  90 47 vv    :   option modifier \n"
    "  90 48 vv    :   control modifier \n"
    "  90 49 vv    :   alt modifier \n"
    "  90 4a vv    :   automation read/off \n"
    "  90 4b vv    :   automation write \n"
    "  90 4c vv    :   automation trim \n"
    "  90 4d vv    :   automation touch \n"
    "  90 4e vv    :   automation latch \n"
    "  90 4f vv    :   automation group \n"
    "  90 50 vv    :   utilities save \n"
    "  90 51 vv    :   utilities undo \n"
    "  90 52 vv    :   utilities cancel \n"
    "  90 53 vv    :   utilities enter \n"
    "  90 54 vv    :   marker \n"
    "  90 55 vv    :   nudge \n"
    "  90 56 vv    :   cycle \n"
    "  90 57 vv    :   drop \n"
    "  90 58 vv    :   replace \n"
    "  90 59 vv    :   click \n"
    "  90 5a vv    :   solo \n"
    "  90 5b vv    :   transport rewind (vv:..) \n"
    "  90 5c vv    :   transport ffwd (vv:..) \n"
    "  90 5d vv    :   transport pause (vv:..) \n"
    "  90 5e vv    :   transport play (vv:..) \n"
    "  90 5f vv    :   transport record (vv:..) \n"
    "  90 60 vv    :   up arrow button  (vv:..) \n"
    "  90 61 vv    :   down arrow button 1 (vv:..) \n"
    "  90 62 vv    :   left arrow button 1 (vv:..) \n"
    "  90 63 vv    :   right arrow button 1 (vv:..) \n"
    "  90 64 vv    :   zoom button (vv:..) \n"
    "  90 65 vv    :   scrub button (vv:..) \n"
    "  90 6x vv    :   fader touch x=8..f \n"
    "  90 70 vv    :   master fader touch \n"
    "pc=>mcu: \n"
    "  f0 00 00 66 14 12 xx <data> f7   : update lcd. xx=offset (0-112), "
    "string. display is 55 chars wide, second line begins at 56, though. \n"
    "  f0 00 00 66 14 08 00 f7          : reset mcu \n"
    "  f0 00 00 66 14 20 0x 03 f7       : put track in vu meter mode, x=track  "
    " \n"
    "  90 73 vv : rude solo light (vv: 7f=on, 00=off, 01=blink) \n"
    "  b0 3x vv : pan display, x=0..7, vv=1..17 (hex) or so \n"
    "  b0 4x vv : right to left of leds. if 0x40 set in vv, dot below char is "
    "set (x=0..11) \n"
    "  d0 yx    : update vu meter, y=track, x=0..c=volume, e=clip on, f=clip "
    "off \n"
    "  ex vv vv : set volume fader, x=track index, 8=master \n";

static int Map(int device, int button, int command_id, bool isRemap)
{
    CSurf_MCULive* mcu = GetSurface(device);
    if (!mcu || !IsInRange(button, BUTTON_COUNT))
    {
        return -1;
    }
    if (isRemap && !IsInRange(command_id, MIDI_DATA_COUNT))
    {
        return -1;
    }
    (isRemap ? mcu->m_button_remap : mcu->m_button_map)[button] = command_id;
    return button;
}

static const char* defstring_SetButtonPressOnly =
    "int\0int,int,bool\0"
    "device,button,isSet\0"
    "Buttons function as press only by default. Set false for press and "
    "release function.";

static int SetButtonPressOnly(int device, int button, bool isSet)
{
    CSurf_MCULive* mcu = GetSurface(device);
    if (!mcu || !IsInRange(button, BUTTON_COUNT))
    {
        return -1;
    }
    mcu->m_press_only_buttons[button] = isSet;
    return button;
}

static const char* defstring_SetButtonPassthrough =
    "int\0int,int,bool\0"
    "device,button,isSet\0"
    "Set button as MIDI passthrough, which can trigger actions in REAPER's "
    "action "
    "list. By default buttons from 0x33 are set, except 0x54, 0x55, 0x5b .. "
    "0x5d and 0x5f. A command from MCULive_Map takes "
    "priority.";

static int SetButtonPassthrough(int device, int button, bool isSet)
{
    CSurf_MCULive* mcu = GetSurface(device);
    if (!mcu || !IsInRange(button, BUTTON_COUNT))
    {
        return -1;
    }
    mcu->m_buttons_passthrough[button] = isSet;
    return button;
}

static const char* defstring_SetDefault =
    "void\0int,bool\0"
    "device,isSet\0"
    "Enables/disables default out-of-the-box operation. While it is disabled, moving or "
    "touching a control doesn't write automation of a track by itself.";

static void SetDefault(int device, bool isSet)
{
    CSurf_MCULive* mcu = GetSurface(device);
    if (!mcu)
    {
        return;
    }
    bool isBack = isSet && !mcu->m_is_default;
    mcu->m_is_default = isSet;
    memset(mcu->m_motor_due, 0, sizeof(mcu->m_motor_due));
    if (isBack) // the script may have changed anything
    {
        mcu->SendEverything();
        mcu->TakeMasterFaderBack();
        g_is_refresh_needed = true;
    }
}

static const char* defstring_SetDisplay =
    "void\0int,int,const char*,int\0"
    "device,pos,message,pad\0"
    "Write to display. 112 characters, 56 per row. Writes pad characters from "
    "pos, "
    "filled up with spaces. With the default operation, a track name or value "
    "replaces the text of its strip when it changes.";

static void SetDisplay(int device, int pos, const char* message, int pad)
{
    CSurf_MCULive* mcu = GetSurface(device);
    if (mcu && !mcu->IsOnDisplay(pos, message, pad)) // a script can write the same text on every cycle
    {
        mcu->UpdateMackieDisplay(pos, message, pad);
    }
}

static const char* defstring_SetOption =
    "void\0int,int\0"
    "option,value\0"
    "1 : surface split point device index \n"
    "2 : 'mode-is-global' bitmask/flags, first 6 bits";

static void SetOption(int option, int value)
{
    if (option == 1)
    {
        g_split_point_idx = value < (int)g_mcu_list.size() ? value : -1;
    }
    if (option == 2)
    {
        g_mode_is_global = value & 0xff;
    }
}

static const char* defstring_GetButtonValue =
    "int\0int,int\0"
    "device,button\0"
    "Get current button state.";

static int GetButtonValue(int device, int button)
{
    CSurf_MCULive* mcu = GetSurface(device);
    if (!mcu || !IsInRange(button, BUTTON_COUNT))
    {
        return -1;
    }
    return mcu->m_button_states[button];
}

static const char* defstring_SetButtonValue =
    "int\0int,int,int\0"
    "device,button,value\0"
    "Set button led/mode/state. Value 0 = off,1 = blink, 0x7f = on, usually.";

static int SetButtonValue(int device, int button, int value)
{
    CSurf_MCULive* mcu = GetSurfaceWithOutput(device);
    if (!mcu || !IsInRange(button, MIDI_DATA_COUNT) || !IsInRange(value, MIDI_DATA_COUNT))
    {
        return -1;
    }
    return mcu->SendButton(button, value) ? value : -1;
}

static const char* defstring_GetEffectName =
    "int\0int,char*,int\0"
    "device,textOut,textOut_sz\0"
    "Gets the track and the effect that the device controls in mode 4 of "
    "MCULive_GetMode, such as Kick: ReaComp. The type and the maker of the effect are "
    "left out, unless it was renamed. Empty when the device controls no effect. "
    "Returns the size of the whole text in bytes, or -1 for an unknown device.";

static int GetEffectName(int device, char* textOut, int textOut_sz)
{
    textOut[0] = 0;
    CSurf_MCULive* mcu = GetSurface(device);
    if (!mcu)
    {
        return -1;
    }
    int effect = mcu->m_is_default ? mcu->GetEffectIndex() : -1;
    if (effect < 0)
    {
        return 0;
    }
    char track[TEXT_SIZE] = "";
    char name[TEXT_SIZE] = "";
    GetTrackName(mcu->m_effect_track, track, TEXT_SIZE);
    GetShortEffectName(mcu->m_effect_track, effect, name);
    char text[(2 * TEXT_SIZE) + 2] = "";
    snprintf(text, sizeof(text), "%s: %s", track, name);
    snprintf(textOut, textOut_sz, "%s", text);
    return (int)strlen(text);
}

// The mapping that a script read last. The mapping window reads every number of one
// plug-in all the time.
struct ReadMapping
{
    char identifier[IDENTIFIER_SIZE]; // or empty
    ParameterMapping mapping;
};

static ReadMapping g_read_mapping;

static const char* defstring_GetFXMapping =
    "int\0const char*,int,int\0"
    "fxIdent,control,number\0"
    "Gets the parameter that MCULive_SetFXMapping has put on a fader or V-Pot, or -1 "
    "when nothing is mapped or an argument is invalid. Returns -2 for ReaEQ, FabFilter "
    "Pro-Q 4 and ReEQ2, which have their own layout and can't be mapped.";

static int GetFXMapping(const char* fxIdent, int control, int number)
{
    if (!fxIdent || !fxIdent[0])
    {
        return -1;
    }
    if (IsEqIdentifier(fxIdent))
    {
        return -2;
    }
    if (strcmp(g_read_mapping.identifier, fxIdent) != 0)
    {
        LoadMapping(&g_read_mapping.mapping, fxIdent);
        snprintf(g_read_mapping.identifier, IDENTIFIER_SIZE, "%s", fxIdent);
    }
    return GetMappedParameter(&g_read_mapping.mapping, control, number);
}

static const char* defstring_GetFaderName =
    "int\0int,int,char*,int\0"
    "device,faderIdx,textOut,textOut_sz\0"
    "Gets the name of the parameter that a zero-indexed fader controls. Number 8 is the "
    "master fader, which can control the parameter that was last touched in REAPER. "
    "Empty when the fader controls no parameter. Returns the size of the whole name in "
    "bytes, or -1 for an unknown device or fader.";

static int GetFaderName(int device, int faderIdx, char* textOut, int textOut_sz)
{
    textOut[0] = 0;
    CSurf_MCULive* mcu = GetSurface(device);
    if (!mcu || !IsInRange(faderIdx, FADER_COUNT))
    {
        return -1;
    }
    if (!mcu->m_is_default || faderIdx > MASTER_FADER)
    {
        return 0;
    }
    char name[TEXT_SIZE] = "";
    Target target = mcu->GetTarget(CONTROL_FADER, faderIdx);
    GetTargetName(&target, name);
    snprintf(textOut, textOut_sz, "%s", name);
    return (int)strlen(name);
}

static const char* defstring_GetFaderText =
    "int\0int,int,char*,int\0"
    "device,faderIdx,textOut,textOut_sz\0"
    "Gets the value that a zero-indexed fader controls as text, such as -3.5 dB "
    "without the unit, 50L for a pan, or up to 6 characters of what a plug-in "
    "shows for a parameter. Empty when the fader controls nothing. "
    "With motor faders turned off, ^ or v follows while the fader has to go up or "
    "down to reach the value, and ? while its position is unknown. "
    "Returns the number of characters, or -1 for an unknown device or fader.";

static int GetFaderText(int device, int faderIdx, char* textOut, int textOut_sz)
{
    textOut[0] = 0;
    CSurf_MCULive* mcu = GetSurface(device);
    if (!mcu || !IsInRange(faderIdx, FADER_COUNT))
    {
        return -1;
    }
    if (!mcu->m_is_default || faderIdx > MASTER_FADER)
    {
        return 0;
    }
    ValidateOutputTrack(); // a script may have just deleted it
    char text[VALUE_TEXT_SIZE] = "";
    mcu->GetFaderText(faderIdx, text);
    snprintf(textOut, textOut_sz, "%s", text);
    return (int)strlen(text);
}

static const char* defstring_GetFaderValue =
    "double\0int,int,int\0"
    "device,faderIdx,param\0"
    "Returns zero-indexed fader parameter value. 0 = lastpos, 1 = "
    "lasttouch, 2 "
    "= lastmove (any fader). Times are in seconds, as from "
    "reaper.time_precise(), and 0 before the first touch or move.";

static double GetFaderValue(int device, int faderIdx, int param)
{
    CSurf_MCULive* mcu = GetSurface(device);
    if (!mcu || !IsInRange(faderIdx, FADER_COUNT))
    {
        return -1;
    }
    if (param == 0)
    {
        return mcu->m_fader_pos[faderIdx];
    }
    if (param == 1)
    {
        return mcu->m_fader_lasttouch[faderIdx];
    }
    if (param == 2)
    {
        return mcu->m_fader_lastmove;
    }
    return -1;
}

static const char* defstring_GetEncoderValue =
    "double\0int,int,int\0"
    "device,encIdx,param\0"
    "Returns zero-indexed encoder parameter value. 0 = lastpos, 1 = "
    "lasttouch";

static double GetEncoderValue(int device, int encIdx, int param)
{
    CSurf_MCULive* mcu = GetSurface(device);
    if (!mcu || !IsInRange(encIdx, STRIP_COUNT))
    {
        return -1;
    }
    if (param == 0)
    {
        return mcu->m_encoder_pos[encIdx];
    }
    if (param == 1)
    {
        return mcu->m_pan_lasttouch[encIdx];
    }
    return -1;
}

static const char* defstring_SetFXMapping =
    "bool\0const char*,int,int,int\0"
    "fxIdent,control,number,parameter\0"
    "Puts a parameter of a plug-in on a fader (control 0) or V-Pot (control 1) in mode "
    "4 of MCULive_GetMode. This is for every instance of the plug-in, in all projects "
    "and on all devices, and REAPER keeps it. fxIdent is the whole fx_ident from "
    "TrackFX_GetNamedConfigParm. The number is 0 to 63 and goes on over the pages of "
    "eight, so 8 is the first strip of page 2. The parameter is REAPER's number, or -1 "
    "to clear the mapping. A control without a mapping has the parameter with its own "
    "number, and one whose parameter the plug-in doesn't have does nothing. The pages go "
    "up to the highest mapped number, also past the last parameter. Returns false when an "
    "argument is invalid, and for ReaEQ, FabFilter Pro-Q 4 and ReEQ2, which have their "
    "own layout and can't be mapped.";

static bool SetFXMapping(const char* fxIdent, int control, int number, int parameter)
{
    if (!fxIdent
        || !fxIdent[0]
        || !IsInRange(control, CONTROL_COUNT)
        || !IsInRange(number, MAPPING_NUMBER_COUNT)
        || parameter < -1
        || IsEqIdentifier(fxIdent))
    {
        return false;
    }
    ParameterMapping mapping = {};
    LoadMapping(&mapping, fxIdent);
    if (mapping.parameters[control][number] == parameter)
    {
        return true;
    }
    mapping.parameters[control][number] = parameter;
    SaveMapping(&mapping, fxIdent);
    g_read_mapping.identifier[0] = 0;
    for (CSurf_MCULive* mcu : g_mcu_list)
    {
        mcu->m_is_mapping_stale = true;
    }
    return true;
}

static const char* defstring_SetFaderValue =
    "int\0int,int,double,int\0"
    "device,faderIdx,val,type\0"
    "Set fader to value 0 ... 1.0. Type 0 = linear, 1 = track "
    "volume, 2 = pan. Returns scaled value. With motor faders turned off, the "
    "position of the fader counts as unknown until it is moved.";

static int SetFaderValue(int device, int faderIdx, double val, int type)
{
    CSurf_MCULive* mcu = GetSurfaceWithOutput(device);
    if (!mcu || !IsInRange(faderIdx, FADER_COUNT) || !IsPart(val))
    {
        return -1;
    }

    int newVal = -1;
    if (type == 0)
    {
        newVal = (int)lround(val * FADER_MAX);
    }
    else if (type == 1)
    {
        newVal = volToInt14(val);
    }
    else if (type == 2)
    {
        newVal = panToInt14((val - 0.5) * 2);
    }
    else
    {
        return -1;
    }

    if (!mcu->SendFader(faderIdx, newVal))
    {
        return -1;
    }
    mcu->m_known_pos[faderIdx] = -1; // the unit may have no motors
    return newVal;
}

static const char* defstring_SetEncoderValue =
    "int\0int,int,double,int\0"
    "device,encIdx,val,type\0"
    "Set encoder to value 0 ... 1.0. Type 0 = linear, 1 = track "
    "volume, 2 = pan. Returns scaled value.";

static int SetEncoderValue(int device, int encIdx, double val, int type)
{
    CSurf_MCULive* mcu = GetSurfaceWithOutput(device);
    if (!mcu || !IsInRange(encIdx, STRIP_COUNT) || !IsPart(val))
    {
        return -1;
    }

    int newVal = -1;
    if (type == 0)
    {
        newVal = (int)(val * 127);
    }
    else if (type == 1)
    {
        newVal = volToChar(val);
    }
    else if (type == 2)
    {
        newVal = panToChar((val - 0.5) * 2);
    }
    else
    {
        return -1;
    }

    return mcu->SendEncoder(encIdx, newVal) ? newVal : -1;
}

static const char* defstring_SetMeterValue =
    "int\0int,int,double,int\0"
    "device,meterIdx,val,type\0"
    "Set meter value 0 ... 1.0. Type 0 = linear, 1 = track "
    "volume (with decay). Returns the meter level 0 ... 12.";

static int SetMeterValue(int device, int meterIdx, double val, int type)
{
    CSurf_MCULive* mcu = GetSurfaceWithOutput(device);
    if (!mcu || !IsInRange(meterIdx, STRIP_COUNT) || !IsPart(val))
    {
        return -1;
    }

    int level = (int)lround(val * VU_MAX_LEVEL);
    if (type == 1)
    {
        mcu->DecayMeter(meterIdx, time_precise());
        mcu->m_meter_db[meterIdx] = std::max(mcu->m_meter_db[meterIdx], VAL2DB(val));
        level = dbToMeterLevel(mcu->m_meter_db[meterIdx]);
    }
    return mcu->SendMeter(meterIdx, level) ? level : -1;
}

static const char* defstring_Reset =
    "int\0int\0"
    "device\0"
    "Reset device. device < 0 resets all and returns number of devices.";

static int Reset(int device)
{
    if (device < 0)
    {
        g_is_refresh_needed = true;
        for (CSurf_MCULive* mcu : g_mcu_list)
        {
            mcu->MCUReset();
        }
        return (int)g_mcu_list.size();
    }
    CSurf_MCULive* mcu = GetSurface(device);
    if (!mcu)
    {
        return -1;
    }
    mcu->MCUReset();
    g_is_refresh_needed = true; // brings the track names back
    return device;
}

static const char* defstring_GetDevice =
    "int\0int,int\0"
    "device,type\0"
    "Get MIDI input or output dev ID. type 0 is input dev, type 1 is output "
    "dev. device < 0 returns number of MCULive devices.";

static int GetDevice(int device, int type)
{
    if (type != 0 && type != 1)
    {
        return -1;
    }
    if (device < 0)
    {
        return (int)g_mcu_list.size();
    }
    CSurf_MCULive* mcu = GetSurface(device);
    if (!mcu)
    {
        return -1;
    }
    return type == 0 ? mcu->m_midi_in_dev : mcu->m_midi_out_dev;
}

static const char* defstring_GetDisplay =
    "int\0int,char*,int\0"
    "device,textOut,textOut_sz\0"
    "Gets the text of the display: 112 characters, 56 per row and 7 per strip. "
    "Works also for a device without a display or a MIDI output. Returns the "
    "number of characters, or -1 for an unknown device.";

static int GetDisplay(int device, char* textOut, int textOut_sz)
{
    textOut[0] = 0;
    CSurf_MCULive* mcu = GetSurface(device);
    if (!mcu)
    {
        return -1;
    }
    snprintf(textOut, textOut_sz, "%.*s", DISPLAY_SIZE, mcu->m_display);
    return DISPLAY_SIZE;
}

static const char* defstring_GetMIDIMessage =
    "int\0int,int,int*,int*,int*,int*,char*,int\0"
    "device,msgIdx,statusOut,data1Out,data2Out,frame_offsetOut,"
    "msgOutOptionalNeedBig,msgOutOptionalNeedBig_sz\0"
    "Gets MIDI message from input buffer/queue. "
    "Gets (pops/pulls) indexed message (status, data1, data2 and frame_offset) "
    "from queue and retval is total size/length left in queue. "
    "E.g. continuously read all indiviual messages with deferred script. "
    "Frame offset resolution is 1/1024000 seconds, not audio samples. "
    "Long messages are returned as optional strings of byte characters. "
    "msgIdx -1 returns size (length) of buffer. "
    "The queue keeps the latest 256 messages of up to 1024 bytes. "
    "Read also non-MCU devices by creating MCULive device with their input. ";

// Lua strings can hold zero bytes, as in a SysEx message, only when the size is
// set with realloc_cmd_ptr().
static void ReturnBytes(char* out, int outSize, const unsigned char* bytes, int size)
{
    if (!out || outSize < 1)
    {
        return;
    }
    char* target = out;
    int targetSize = outSize;
    if (realloc_cmd_ptr(&target, &targetSize, size) && target)
    {
        memcpy(target, bytes, std::min(size, targetSize));
        return;
    }
    // Called by another extension with a plain buffer
    int copied = std::min(size, outSize - 1);
    memcpy(out, bytes, copied);
    out[copied] = 0;
}

static int GetMIDIMessage(
    int device,
    int msgIdx,
    int* statusOut,
    int* data1Out,
    int* data2Out,
    int* frame_offsetOut,
    char* msgOutOptionalNeedBig,
    int msgOutOptionalNeedBig_sz
)
{
    CSurf_MCULive* mcu = GetSurface(device);
    if (!mcu)
    {
        return -1;
    }
    MidiInbox* inbox = mcu->m_inbox.get();
    if (inbox->count == 0 || msgIdx == -1)
    {
        return inbox->count;
    }
    if (!IsInRange(msgIdx, inbox->count))
    {
        return -1;
    }

    const InboxMessage* message = GetFromInbox(inbox, msgIdx);
    *statusOut = message->bytes[0];
    *data1Out = message->size > 1 ? message->bytes[1] : 0;
    *data2Out = message->size > 2 ? message->bytes[2] : 0;
    *frame_offsetOut = message->frameOffset;
    if (message->size > 3)
    {
        ReturnBytes(msgOutOptionalNeedBig, msgOutOptionalNeedBig_sz, message->bytes, message->size);
    }
    else if (msgOutOptionalNeedBig && msgOutOptionalNeedBig_sz > 0)
    {
        msgOutOptionalNeedBig[0] = 0;
    }
    RemoveFromInbox(inbox, msgIdx);
    return inbox->count;
}

static const char* defstring_GetMode =
    "int\0int,bool*,int*\0"
    "device,isFlipOut,eqBandOut\0"
    "Gets what the device controls: 1 = tracks, 2 = sends to the selected track, "
    "4 = the parameters of an effect, "
    "0 = nothing, since a script has disabled the default operation, or -1 for "
    "an unknown device. Flip swaps the faders and the V-Pots, and is never on in "
    "mode 4. When the effect in mode 4 is a supported EQ, eqBand is the band on the "
    "V-Pots, counted from 1, and the faders are the gains of the eight bands around "
    "it, such as 9 to 16. eqBand is -1 when the EQ button was used and the track has "
    "no EQ, and otherwise 0.";

static int GetMode(int device, bool* isFlipOut, int* eqBandOut)
{
    CSurf_MCULive* mcu = GetSurface(device);
    bool isDefault = mcu && mcu->m_is_default;
    *isFlipOut = isDefault && mcu->IsFlipped();
    *eqBandOut = isDefault ? mcu->GetEqBand() : 0;
    if (!mcu)
    {
        return -1;
    }
    return isDefault ? mcu->m_mode : 0;
}

static const char* defstring_SendMIDIMessage =
    "int\0int,int,int,int,const char*,int\0"
    "device,status,data1,data2,msgInOptional,msgInOptional_sz\0"
    "Sends MIDI message to device. If string is provided, individual bytes are "
    "not sent. Returns number of sent bytes, or -1 for an invalid message. The "
    "string holds one message of up to 1024 bytes, such as SysEx from 0xf0 to "
    "0xf7.";

static int
SendMIDIMessage(int device, int status, int data1, int data2, const char* msgInOptional, int msgInOptional_sz)
{
    CSurf_MCULive* mcu = GetSurface(device);
    if (!mcu)
    {
        return -1;
    }
    if (!mcu->m_midiout)
    {
        return 0;
    }

    unsigned char bytes[3] = {(unsigned char)status, (unsigned char)data1, (unsigned char)data2};
    const unsigned char* message = bytes;
    int size = 3;
    // REAPER counts the terminator of a string, so an empty one has size 1.
    if (msgInOptional && msgInOptional_sz > 0 && msgInOptional[0])
    {
        message = (const unsigned char*)msgInOptional;
        size = msgInOptional_sz;
    }
    size = GetMidiMessageSize(message, size);
    if (size < 1 || size > MIDI_MESSAGE_MAX_SIZE)
    {
        return -1;
    }
    if ((message[0] & 0xf0) == 0xe0)
    {
        mcu->m_known_pos[message[0] & 0x0f] = -1; // as in SetFaderValue
    }
    if (message[0] == 0xf0)
    {
        mcu->m_is_display_known = false;
    }
    return mcu->m_midiout->SendBytes(message, size) ? size : 0;
}

struct ApiFunction
{
    const char* name;
    void* function;
    const char* definitionName;
    const char* definition;
    const char* varargName;
    void* vararg;
};

#define API_FUNCTION(name)       \
    {"API_MCULive_" #name,       \
     (void*)&(name),             \
     "APIdef_MCULive_" #name,    \
     defstring_##name,           \
     "APIvararg_MCULive_" #name, \
     (void*)REASCRIPT_CALL(name)}

void RegisterAPI()
{
    const ApiFunction functions[] = {
        API_FUNCTION(GetButtonValue),
        API_FUNCTION(GetDevice),
        API_FUNCTION(GetDisplay),
        API_FUNCTION(GetEffectName),
        API_FUNCTION(GetEncoderValue),
        API_FUNCTION(GetFXMapping),
        API_FUNCTION(GetFaderName),
        API_FUNCTION(GetFaderText),
        API_FUNCTION(GetFaderValue),
        API_FUNCTION(GetMIDIMessage),
        API_FUNCTION(GetMode),
        API_FUNCTION(Map),
        API_FUNCTION(Reset),
        API_FUNCTION(SendMIDIMessage),
        API_FUNCTION(SetButtonPassthrough),
        API_FUNCTION(SetButtonPressOnly),
        API_FUNCTION(SetButtonValue),
        API_FUNCTION(SetDefault),
        API_FUNCTION(SetDisplay),
        API_FUNCTION(SetEncoderValue),
        API_FUNCTION(SetFXMapping),
        API_FUNCTION(SetFaderValue),
        API_FUNCTION(SetMeterValue),
        API_FUNCTION(SetOption),
    };
    for (const ApiFunction& api : functions)
    {
        plugin_register(api.name, api.function);
        plugin_register(api.definitionName, (void*)api.definition);
        plugin_register(api.varargName, api.vararg);
    }
}

} // namespace ReaMCULive
