#include "equalizer.h"

#include <algorithm>
#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <reaper_plugin_functions.h>

#include <WDL/db2val.h>

#define TYPE_MAX           16
#define PARAMETERS_IN_BAND 3 // of ReaEQ: frequency, gain and bandwidth
#define REAEQ_BELLS        2 // all kinds of bells, for TrackFX_SetEQParam()
#define NAME_SIZE          512
#define GAIN_STEP_DB       0.5
#define START_BAND_COUNT   8    // of an inserted EQ
#define FACTORY_PRESET     (-2) // for TrackFX_SetPresetByIndex()

// What a type of band has
#define HAS_GAIN     1
#define HAS_SLOPE    2
#define HAS_DYNAMICS 4

namespace ReaMCULive
{

// What the values of a parameter mean
enum
{
    SCALE_NONE,
    SCALE_LINEAR,
    SCALE_LOGARITHMIC,
    SCALE_REAEQ_FREQUENCY,
    SCALE_REAEQ_GAIN,
    SCALE_SHOWN, // only the text of the plug-in tells
};

struct EqScale
{
    int type;
    double low; // in Hz, dB, dB per octave, octaves, or as a Q
    double high;
    double step; // of a V-Pot, as a part of the range
};

// The first five are in the same order for all EQs.
enum
{
    TYPE_LOW_CUT,
    TYPE_LOW_SHELF,
    TYPE_BELL,
    TYPE_HIGH_SHELF,
    TYPE_HIGH_CUT,
};

struct EqType
{
    int code; // of the plug-in
    const char* name;
    int flags;
};

struct EqModel
{
    const char* name;                               // is also in the name that REAPER shows
    const char* identifier;                         // is in fx_ident, wherever the plug-in is installed
    const char* searches[2];                        // for TrackFX_AddByName(), as the name can be changed
    const char* bandName;                           // before the number of the band
    const char* parameterNames[EQ_PARAMETER_COUNT]; // after it
    EqScale scales[EQ_CONTROL_COUNT];
    EqType types[TYPE_MAX]; // in the order of the V-Pot
};

// Read from REAPER 7.86 with ReaEQ, Pro-Q 4 and ReEQ2 2.4. REAPER shows plain
// numbers for ReEQ2; their scales are in ReEQ2.jsfx.
static const EqModel g_models[EQ_KIND_COUNT] = {
    {},
    {
     "ReaEQ", "<1919247729",
     {"VST:<1919247729", "ReaEQ"},
     nullptr, // its parameters are found by their number
        {},
     {
            {SCALE_REAEQ_FREQUENCY, 20., 24000., 0.005},
            {SCALE_REAEQ_GAIN, 0., 0., 0.},
            {SCALE_LINEAR, 0., 4., 0.005},
        }, {
            {4, "LoCut", 0},
            {0, "LoShlf", HAS_GAIN},
            {8, "Bell", HAS_GAIN},
            {1, "HiShlf", HAS_GAIN},
            {3, "HiCut", 0},
            {6, "Notch", 0},
            {7, "BPass", 0},
            {5, "APass", 0},
            {10, "ParBP", 0},
            {9, "BellA", HAS_GAIN},
            {2, "BellA2", HAS_GAIN},
        }, },
    {
     "Pro-Q 4", "Pro-Q 4",
     {"VST:<934538646", "Pro-Q 4"},
     "Band ", {
            "Frequency",
            "Gain",
            "Q",
            "Shape",
            "Slope",
            "Dynamic Range",
            "Threshold",
            "Enabled",
            "Used",
            "Dynamics Enabled",
            "Dynamics Auto", // is on for manual
        }, {
            {SCALE_LOGARITHMIC, 10., 30000., 0.005},
            {SCALE_LINEAR, -30., 30., 0.},
            {SCALE_LOGARITHMIC, 0.025, 40., 0.005},
            {},
            {SCALE_SHOWN, 0., 0., 0.1}, // 0, 6 .. 36, 48, 72 and 96 dB per octave, and brickwall
            {SCALE_LINEAR, -30., 30., 0.5 / 60.},
            {SCALE_SHOWN, 0., 0., 1. / 60.}, // automatic at the end
        }, {
            {2, "LoCut", HAS_SLOPE},
            {1, "LoShlf", HAS_GAIN | HAS_SLOPE | HAS_DYNAMICS},
            {0, "Bell", HAS_GAIN | HAS_SLOPE | HAS_DYNAMICS},
            {3, "HiShlf", HAS_GAIN | HAS_SLOPE | HAS_DYNAMICS},
            {4, "HiCut", HAS_SLOPE},
            {5, "Notch", HAS_SLOPE},
            {6, "BPass", HAS_SLOPE},
            {9, "APass", HAS_SLOPE},
            {7, "Tilt", HAS_GAIN | HAS_SLOPE | HAS_DYNAMICS},
            {8, "FlatT", HAS_GAIN | HAS_SLOPE | HAS_DYNAMICS},
        }, },
    {
     "ReEQ2", "ReEQ2.jsfx",
     {"JS:ReEQ2.jsfx", "JS:ReEQ2"},
     "Filter", {
            "Frequency",
            "Gain",
            "Q",
            "Type",
            "Slope",
            "Dynamic Range",
            "Dynamic Threshold",
            "Mode",
            nullptr,
            "Dynamic",
            nullptr,
        }, {
            {SCALE_LOGARITHMIC, 10., 30001.636, 0.005}, // 0 to 104, where 100 is 22050 Hz
            {SCALE_LINEAR, -18., 18., 0.},
            {SCALE_LOGARITHMIC, 0.1, 40., 0.005},
            {},
            {SCALE_LINEAR, 6., 120., 1. / 19.},
            {SCALE_LINEAR, -24., 24., 0.5 / 48.},
            {SCALE_LINEAR, -60., 0., 1. / 60.},
        }, {
            // The slope parameter is only for cuts, and dynamics are only for shelves and bells.
            {2, "LoCut", HAS_SLOPE},
            {3, "LoShlf", HAS_GAIN | HAS_DYNAMICS},
            {0, "Bell", HAS_GAIN | HAS_DYNAMICS},
            {4, "HiShlf", HAS_GAIN | HAS_DYNAMICS},
            {6, "HiCut", HAS_SLOPE},
            {7, "Notch", 0},
            {8, "BPass", 0},
            {11, "APass", 0},
            {9, "Tilt", HAS_GAIN},
            {10, "Pultec", HAS_GAIN},
            {12, "VintLo", HAS_GAIN},
            {13, "VintHi", HAS_GAIN},
            {1, "LoCutL", HAS_SLOPE}, // legacy
            {5, "HiCutL", HAS_SLOPE},
        }, },
};

// What an inserted EQ starts with
struct StartBand
{
    int type;
    double frequency;
};

static const StartBand g_start_bands[START_BAND_COUNT] = {
    {   TYPE_LOW_CUT,    80.},
    { TYPE_LOW_SHELF,   100.},
    {      TYPE_BELL,   250.},
    {      TYPE_BELL,   800.},
    {      TYPE_BELL,  2500.},
    {      TYPE_BELL,  5000.},
    {TYPE_HIGH_SHELF, 10000.},
    {  TYPE_HIGH_CUT, 16000.},
};

enum
{
    BAND_UNUSED,
    BAND_OFF,
    BAND_ON,
};

static const EqModel* GetModel(const EqControl* control)
{
    return &g_models[control->equalizer->kind];
}

static int GetTypeCount(const EqModel* model)
{
    int count = 0;
    while (count < TYPE_MAX && model->types[count].name)
    {
        count++;
    }
    return count;
}

const char* GetEqKindName(int kind)
{
    return g_models[kind].name;
}

// The text is the fx_ident or the fx_name of an effect.
static int FindKindInText(const char* text, bool isIdentifier)
{
    for (int kind = EQ_NONE + 1; kind < EQ_KIND_COUNT; kind++)
    {
        if (strstr(text, isIdentifier ? g_models[kind].identifier : g_models[kind].name))
        {
            return kind;
        }
    }
    return EQ_NONE;
}

static int FindKind(MediaTrack* track, int effect)
{
    char text[IDENTIFIER_SIZE] = "";
    TrackFX_GetNamedConfigParm(track, effect, "fx_ident", text, sizeof(text));
    if (text[0])
    {
        return FindKindInText(text, true);
    }
    TrackFX_GetNamedConfigParm(track, effect, "fx_name", text, sizeof(text)); // it is offline
    return FindKindInText(text, false);
}

bool IsEqIdentifier(const char* identifier)
{
    return FindKindInText(identifier, true) != EQ_NONE;
}

int FindEq(MediaTrack* track)
{
    int count = TrackFX_GetCount(track);
    for (int i = 0; i < count; i++)
    {
        if (FindKind(track, i) != EQ_NONE)
        {
            return i;
        }
    }
    return -1;
}

static int CountReaEqBands(MediaTrack* track, int effect, int bandType)
{
    int count = 0;
    for (int band = 0;; band++)
    {
        int type = -1;
        int index = 0;
        int parameterType = 0;
        double value = 0;
        if (!TrackFX_GetEQParam(track, effect, band * PARAMETERS_IN_BAND, &type, &index, &parameterType, &value)
            || type < 0)
        {
            return count;
        }
        if (bandType < 0 || type == bandType)
        {
            count++;
        }
    }
}

// Finds the parameters by their names, such as "Band 1 Gain" or "Filter1 Gain",
// since their numbers can change between versions.
static void FindParameters(Equalizer* equalizer, MediaTrack* track, int effect)
{
    const EqModel* model = &g_models[equalizer->kind];
    size_t bandNameSize = strlen(model->bandName);
    for (int i = 0; i < equalizer->parameterCount; i++)
    {
        char name[NAME_SIZE] = "";
        TrackFX_GetParamName(track, effect, i, name, sizeof(name));
        if (strncmp(name, model->bandName, bandNameSize) != 0)
        {
            continue;
        }
        char* rest = nullptr;
        int band = (int)strtol(name + bandNameSize, &rest, 10) - 1;
        if (band < 0 || band >= EQ_BAND_MAX || *rest != ' ')
        {
            continue;
        }
        for (int k = 0; k < EQ_PARAMETER_COUNT; k++)
        {
            if (!model->parameterNames[k] || strcmp(rest + 1, model->parameterNames[k]) != 0)
            {
                continue;
            }
            equalizer->parameters[band][k] = (short)i;
            if (k == EQ_ON)
            {
                equalizer->bandCount = std::max(equalizer->bandCount, band + 1);
            }
        }
    }
}

void DescribeEq(Equalizer* equalizer, MediaTrack* track, int effect)
{
    *equalizer = {};
    memset(equalizer->parameters, 0xff, sizeof(equalizer->parameters));
    equalizer->kind = FindKind(track, effect);
    if (TrackFX_GetOffline(track, effect))
    {
        return;
    }
    equalizer->parameterCount = TrackFX_GetNumParams(track, effect);
    if (equalizer->kind == EQ_NONE)
    {
        return;
    }
    if (equalizer->kind == EQ_REAEQ)
    {
        equalizer->bandCount = CountReaEqBands(track, effect, -1) + 1; // the last one is to add
    }
    else
    {
        FindParameters(equalizer, track, effect);
    }
}

static int GetParameter(const EqControl* control, int parameter)
{
    if (control->equalizer->kind != EQ_REAEQ)
    {
        return control->equalizer->parameters[control->band][parameter];
    }
    return parameter < PARAMETERS_IN_BAND ? (control->band * PARAMETERS_IN_BAND) + parameter : -1;
}

int GetEqParameter(const EqControl* control)
{
    return GetParameter(control, control->id);
}

static double GetRaw(const EqControl* control, int index, double* minimum, double* maximum)
{
    double middle = 0;
    return TrackFX_GetParamEx(control->track, control->effect, index, minimum, maximum, &middle);
}

// Returns the value as a part of the range, which can be above 1 for ReaEQ.
static double GetPart(const EqControl* control, int parameter)
{
    int index = GetParameter(control, parameter);
    if (index < 0)
    {
        return 0;
    }
    double minimum = 0;
    double maximum = 1;
    double value = GetRaw(control, index, &minimum, &maximum);
    return maximum > minimum ? (value - minimum) / (maximum - minimum) : 0;
}

static void SetPart(const EqControl* control, int parameter, double part)
{
    int index = GetParameter(control, parameter);
    if (index < 0)
    {
        return;
    }
    double minimum = 0;
    double maximum = 1;
    GetRaw(control, index, &minimum, &maximum);
    TrackFX_SetParam(control->track, control->effect, index, minimum + (part * (maximum - minimum)));
}

// Sets a parameter that no fader or V-Pot holds.
static void SetPartOnce(const EqControl* control, int parameter, double part)
{
    SetPart(control, parameter, part);
    int index = GetParameter(control, parameter);
    if (index >= 0)
    {
        TrackFX_EndParamEdit(control->track, control->effect, index);
    }
}

static double PartToUnits(const EqScale* scale, double part)
{
    switch (scale->type)
    {
    case SCALE_LINEAR:
        return scale->low + (part * (scale->high - scale->low));
    case SCALE_LOGARITHMIC:
        return scale->low * pow(scale->high / scale->low, part);
    case SCALE_REAEQ_FREQUENCY:
        return scale->low + ((pow(401., part) - 1.) / 400. * (scale->high - scale->low));
    case SCALE_REAEQ_GAIN:
        return VAL2DB(part * 4.);
    default:
        return 0;
    }
}

static double UnitsToPart(const EqScale* scale, double units)
{
    switch (scale->type)
    {
    case SCALE_LINEAR:
        return (units - scale->low) / (scale->high - scale->low);
    case SCALE_LOGARITHMIC:
        return log(units / scale->low) / log(scale->high / scale->low);
    case SCALE_REAEQ_FREQUENCY:
        return log(((units - scale->low) / (scale->high - scale->low) * 400.) + 1.) / log(401.);
    case SCALE_REAEQ_GAIN:
        return DB2VAL(units) / 4.;
    default:
        return 0;
    }
}

static double GetUnits(const EqControl* control, int parameter)
{
    return PartToUnits(&GetModel(control)->scales[parameter], GetPart(control, parameter));
}

static double GetGainPart(const EqControl* control, double gain)
{
    return UnitsToPart(&GetModel(control)->scales[EQ_GAIN], gain);
}

static int GetReaEqSetting(const EqControl* control, const char* name)
{
    char key[32] = "";
    char value[32] = "";
    snprintf(key, sizeof(key), "%s%d", name, control->band);
    TrackFX_GetNamedConfigParm(control->track, control->effect, key, value, sizeof(value));
    return (int)strtol(value, nullptr, 10);
}

// REAPER returns false for these, but changes them.
static void SetReaEqSetting(const EqControl* control, const char* name, int value)
{
    char key[32] = "";
    char text[32] = "";
    snprintf(key, sizeof(key), "%s%d", name, control->band);
    snprintf(text, sizeof(text), "%d", value);
    TrackFX_SetNamedConfigParm(control->track, control->effect, key, text);
}

// REAPER makes no undo step for a changed setting or an added band until a
// parameter is set, so this sets the global gain to the value it has.
static void ReportReaEqChange(const EqControl* control)
{
    int globalGain = CountReaEqBands(control->track, control->effect, -1) * PARAMETERS_IN_BAND;
    double minimum = 0;
    double maximum = 0;
    double value = GetRaw(control, globalGain, &minimum, &maximum);
    TrackFX_SetParam(control->track, control->effect, globalGain, value);
    TrackFX_EndParamEdit(control->track, control->effect, globalGain);
}

static int GetBandState(const EqControl* control)
{
    switch (control->equalizer->kind)
    {
    case EQ_REAEQ:
        if (control->band >= control->equalizer->bandCount - 1)
        {
            return BAND_UNUSED;
        }
        return GetReaEqSetting(control, "BANDENABLED") ? BAND_ON : BAND_OFF;
    case EQ_PRO_Q_4:
        if (GetPart(control, EQ_USED) < 0.5)
        {
            return BAND_UNUSED;
        }
        return GetPart(control, EQ_ON) < 0.5 ? BAND_OFF : BAND_ON;
    default:
        return (int)lround(GetPart(control, EQ_ON) * BAND_ON); // ReEQ2 has the same three states
    }
}

static void SetBandState(const EqControl* control, int state)
{
    switch (control->equalizer->kind)
    {
    case EQ_REAEQ:
        SetReaEqSetting(control, "BANDENABLED", state == BAND_ON);
        break;
    case EQ_PRO_Q_4:
        SetPart(control, EQ_ON, state == BAND_ON);
        if (GetPart(control, EQ_USED) < 0.5)
        {
            SetPartOnce(control, EQ_USED, 1.);
        }
        break;
    default:
        SetPart(control, EQ_ON, (double)state / BAND_ON);
    }
}

// Returns the index in the types of the model, or -1 for an unknown type.
static int GetType(const EqControl* control)
{
    const EqModel* model = GetModel(control);
    int count = GetTypeCount(model);
    int code = control->equalizer->kind == EQ_REAEQ ? GetReaEqSetting(control, "BANDTYPE")
                                                    : (int)lround(GetPart(control, EQ_TYPE) * (count - 1));
    for (int i = 0; i < count; i++)
    {
        if (model->types[i].code == code)
        {
            return i;
        }
    }
    return -1;
}

static void SetType(const EqControl* control, int type)
{
    const EqModel* model = GetModel(control);
    // NOLINTNEXTLINE(clang-analyzer-security.ArrayBound): every model has types
    int code = model->types[type].code;
    if (control->equalizer->kind == EQ_REAEQ)
    {
        SetReaEqSetting(control, "BANDTYPE", code);
    }
    else
    {
        SetPart(control, EQ_TYPE, (double)code / (GetTypeCount(model) - 1));
    }
}

bool HasEqControl(const EqControl* control)
{
    if (control->band < 0 || control->band >= control->equalizer->bandCount)
    {
        return false;
    }
    if (control->id == EQ_ON)
    {
        return true;
    }
    if (GetBandState(control) == BAND_UNUSED)
    {
        return false;
    }
    if (control->equalizer->kind == EQ_REAEQ && control->id == EQ_TYPE)
    {
        return true;
    }
    if (GetEqParameter(control) < 0)
    {
        return false;
    }
    int type = GetType(control);
    int flags = type < 0 ? 0 : GetModel(control)->types[type].flags;
    switch (control->id)
    {
    case EQ_GAIN:
        return flags & HAS_GAIN;
    case EQ_SLOPE:
        return flags & HAS_SLOPE;
    case EQ_DYNAMIC_RANGE:
    case EQ_THRESHOLD:
        return flags & HAS_DYNAMICS;
    default:
        return true;
    }
}

// The range that is in effect: 0 dB while the dynamics are off
static double GetRangePart(const EqControl* control)
{
    return GetPart(control, EQ_DYNAMICS_ON) < 0.5 ? 0.5 : GetPart(control, EQ_DYNAMIC_RANGE);
}

// Whether the plug-in chooses the threshold
static bool IsThresholdAutomatic(const EqControl* control)
{
    return GetParameter(control, EQ_DYNAMICS_MANUAL) >= 0 && GetPart(control, EQ_DYNAMICS_MANUAL) < 0.5;
}

double GetEqPosition(const EqControl* control)
{
    double position = 0;
    switch (control->id)
    {
    case EQ_GAIN:
        position = (GetUnits(control, EQ_GAIN) / (2. * EQ_GAIN_RANGE_DB)) + 0.5;
        break;
    case EQ_TYPE:
        position = (double)GetType(control) / (GetTypeCount(GetModel(control)) - 1);
        break;
    case EQ_DYNAMIC_RANGE:
        position = GetRangePart(control);
        break;
    case EQ_ON:
        position = GetBandState(control) == BAND_ON;
        break;
    default:
        position = GetPart(control, control->id);
    }
    return std::min(std::max(position, 0.), 1.);
}

void GetEqControlName(const EqControl* control, char text[EQ_TEXT_SIZE])
{
    const char* names[] = {"Freq", "Gain", "Q", "Type", "Slope", "Range", "Thresh"};
    int number = control->band + 1;
    if (control->id == EQ_ON)
    {
        snprintf(text, EQ_TEXT_SIZE, number < 10 ? "Band %d" : "Band%d", number);
    }
    else if (control->id == EQ_Q && control->equalizer->kind == EQ_REAEQ)
    {
        snprintf(text, EQ_TEXT_SIZE, "BW"); // in octaves
    }
    else
    {
        snprintf(text, EQ_TEXT_SIZE, "%s", names[control->id]);
    }
}

// Writes the number with one or two decimals.
static void FormatDecimals(double value, int decimals, char text[EQ_TEXT_SIZE])
{
    int scale = decimals == 1 ? 10 : 100;
    int number = (int)floor((fabs(value) * scale) + 0.5);
    snprintf(
        text,
        EQ_TEXT_SIZE,
        "%s%d.%0*d",
        value < 0 && number > 0 ? "-" : "",
        number / scale,
        decimals,
        number % scale
    );
}

// 80, 2.5k, 13.2k
static void FormatFrequency(double frequency, char text[EQ_TEXT_SIZE])
{
    if (frequency < 999.5)
    {
        snprintf(text, EQ_TEXT_SIZE, "%d", (int)lround(frequency));
        return;
    }
    FormatDecimals(frequency / 1000., frequency < 9995. ? 2 : 1, text);
    int length = (int)strlen(text);
    while (text[length - 1] == '0')
    {
        length--;
    }
    if (text[length - 1] == '.')
    {
        length--;
    }
    snprintf(text + length, EQ_TEXT_SIZE - length, "k");
}

static void FormatDecibels(double decibels, char text[EQ_TEXT_SIZE])
{
    if (decibels <= -150.) // the lowest value of VAL2DB
    {
        snprintf(text, EQ_TEXT_SIZE, "-inf");
    }
    else
    {
        FormatDecimals(decibels, 1, text);
    }
}

// Reads the number at the start of the text, with a decimal point or comma whatever
// the language of the system. Returns false when there is none.
static bool ReadDecimal(const char* text, double* number)
{
    while (*text == ' ')
    {
        text++;
    }
    bool isNegative = *text == '-';
    if (*text == '-' || *text == '+')
    {
        text++;
    }
    if (!isdigit((unsigned char)*text))
    {
        return false;
    }
    double value = 0;
    for (; isdigit((unsigned char)*text); text++)
    {
        value = (value * 10.) + (*text - '0');
    }
    if (*text == '.' || *text == ',')
    {
        text++;
    }
    else
    {
        text = "";
    }
    for (double unit = 0.1; isdigit((unsigned char)*text); text++, unit /= 10.)
    {
        value += (*text - '0') * unit;
    }
    *number = isNegative ? -value : value;
    return true;
}

// Shortens the text of the plug-in, such as "12 dB/oct", "Brickwall" or "-20.0 dB".
static void FormatShown(const EqControl* control, char text[EQ_TEXT_SIZE])
{
    char shown[NAME_SIZE] = "";
    TrackFX_GetFormattedParamValue(control->track, control->effect, GetEqParameter(control), shown, sizeof(shown));
    double number = 0;
    if (!ReadDecimal(shown, &number))
    {
        snprintf(text, EQ_TEXT_SIZE, "%.5s", shown);
    }
    else if (control->id == EQ_SLOPE)
    {
        snprintf(text, EQ_TEXT_SIZE, "%d", (int)lround(number));
    }
    else
    {
        FormatDecibels(number, text);
    }
}

void GetEqText(const EqControl* control, char text[EQ_TEXT_SIZE])
{
    const EqModel* model = GetModel(control);
    double units = GetUnits(control, control->id);
    text[0] = 0;
    if (control->id == EQ_THRESHOLD && IsThresholdAutomatic(control))
    {
        snprintf(text, EQ_TEXT_SIZE, "Auto");
        return;
    }
    if (model->scales[control->id].type == SCALE_SHOWN)
    {
        FormatShown(control, text);
        return;
    }
    switch (control->id)
    {
    case EQ_FREQUENCY:
        FormatFrequency(units, text);
        break;
    case EQ_GAIN:
    case EQ_THRESHOLD:
        FormatDecibels(units, text);
        break;
    case EQ_Q:
        FormatDecimals(units, units < 9.995 ? 2 : 1, text);
        break;
    case EQ_TYPE:
    {
        int type = GetType(control);
        snprintf(text, EQ_TEXT_SIZE, "%s", type < 0 ? "?" : model->types[type].name);
        break;
    }
    case EQ_SLOPE:
        snprintf(text, EQ_TEXT_SIZE, "%d", (int)lround(units));
        break;
    case EQ_DYNAMIC_RANGE:
        FormatDecibels(PartToUnits(&model->scales[EQ_DYNAMIC_RANGE], GetRangePart(control)), text);
        break;
    case EQ_ON:
    {
        const char* names[] = {"Unused", "Off", "On"};
        snprintf(text, EQ_TEXT_SIZE, "%s", names[GetBandState(control)]);
        break;
    }
    default:
        break;
    }
}

void SetEqGain(const EqControl* control, double position)
{
    double gain = ((position * 2.) - 1.) * EQ_GAIN_RANGE_DB;
    SetPart(control, EQ_GAIN, GetGainPart(control, gain));
}

// Stays in the range of the controls, or where it is outside of them.
static void TurnGain(const EqControl* control, int steps)
{
    double gain = GetUnits(control, EQ_GAIN);
    double turned = gain + (steps * GAIN_STEP_DB);
    turned = std::min(std::max(turned, std::min(-EQ_GAIN_RANGE_DB, gain)), std::max(EQ_GAIN_RANGE_DB, gain));
    SetPart(control, EQ_GAIN, GetGainPart(control, turned));
}

static void AddBand(const EqControl* control)
{
    if (control->equalizer->kind == EQ_REAEQ)
    {
        // Asking for one bell more than there are adds it after the other bands. A
        // parameter that TrackFX_SetEQParam() sets ignores TrackFX_SetParam() from
        // then on, so this asks for one that doesn't exist.
        int bellCount = CountReaEqBands(control->track, control->effect, REAEQ_BELLS);
        TrackFX_SetEQParam(control->track, control->effect, REAEQ_BELLS, bellCount, PARAMETERS_IN_BAND, 0, true);
        return;
    }
    // The values can be left from a band that was removed.
    SetType(control, TYPE_BELL);
    TrackFX_EndParamEdit(control->track, control->effect, GetParameter(control, EQ_TYPE));
    SetPartOnce(control, EQ_GAIN, GetGainPart(control, 0));
    if (control->equalizer->kind == EQ_PRO_Q_4)
    {
        SetPartOnce(control, EQ_DYNAMIC_RANGE, 0.5);
    }
    else
    {
        SetPartOnce(control, EQ_DYNAMICS_ON, 0);
    }
    SetBandState(control, BAND_ON);
}

static void TurnType(const EqControl* control, int steps)
{
    int type = GetType(control);
    int turned = std::min(std::max(std::max(type, 0) + steps, 0), GetTypeCount(GetModel(control)) - 1);
    if (turned == type)
    {
        return;
    }
    SetType(control, turned);
    if (control->equalizer->kind == EQ_REAEQ)
    {
        ReportReaEqChange(control);
    }
}

static void TurnSwitch(const EqControl* control, bool isOn)
{
    int state = GetBandState(control);
    if (isOn ? state == BAND_ON : state != BAND_ON)
    {
        return;
    }
    if (state == BAND_UNUSED)
    {
        AddBand(control);
    }
    else
    {
        SetBandState(control, isOn ? BAND_ON : BAND_OFF);
    }
    if (control->equalizer->kind == EQ_REAEQ)
    {
        ReportReaEqChange(control);
    }
}

void TurnEqControl(const EqControl* control, int steps)
{
    if (steps == 0)
    {
        return;
    }
    const EqModel* model = GetModel(control);
    double step = model->scales[control->id].step;
    double part = GetPart(control, control->id);
    switch (control->id)
    {
    case EQ_GAIN:
        TurnGain(control, steps);
        return;
    case EQ_TYPE:
        TurnType(control, steps);
        return;
    case EQ_ON:
        TurnSwitch(control, steps > 0);
        return;
    case EQ_SLOPE:
        part = floor((part / step) + 0.5) * step;
        break;
    case EQ_DYNAMIC_RANGE:
        part = GetRangePart(control);
        break;
    default:
        break;
    }
    SetPart(control, control->id, std::min(std::max(part + (steps * step), 0.), 1.));

    // After the value, so that the old one is not heard
    if (control->id == EQ_DYNAMIC_RANGE && GetPart(control, EQ_DYNAMICS_ON) < 0.5)
    {
        SetPartOnce(control, EQ_DYNAMICS_ON, 1.);
    }
    if (control->id == EQ_THRESHOLD && IsThresholdAutomatic(control))
    {
        SetPartOnce(control, EQ_DYNAMICS_MANUAL, 1.);
    }
}

static void SetStartBand(const EqControl* control, const StartBand* start)
{
    const EqModel* model = GetModel(control);
    bool isCut = start->type == TYPE_LOW_CUT || start->type == TYPE_HIGH_CUT;
    bool isShelf = start->type == TYPE_LOW_SHELF || start->type == TYPE_HIGH_SHELF;
    SetBandState(control, isCut ? BAND_OFF : BAND_ON);
    SetType(control, start->type);
    SetPart(control, EQ_FREQUENCY, UnitsToPart(&model->scales[EQ_FREQUENCY], start->frequency));
    SetPart(control, EQ_GAIN, GetGainPart(control, 0));
    if (control->equalizer->kind == EQ_REAEQ) // as its own bands start
    {
        SetPart(control, EQ_Q, UnitsToPart(&model->scales[EQ_Q], isShelf ? 0.8 : 2.));
    }
    if (control->equalizer->kind == EQ_REEQ2) // as the other EQs start
    {
        SetPart(control, EQ_SLOPE, UnitsToPart(&model->scales[EQ_SLOPE], 12.));
    }
    for (int i = 0; i < EQ_PARAMETER_COUNT; i++)
    {
        if (GetParameter(control, i) >= 0)
        {
            TrackFX_EndParamEdit(control->track, control->effect, GetParameter(control, i));
        }
    }
}

// Returns the index of the new effect, or -1.
static int AddEffect(MediaTrack* track, int kind)
{
    for (const char* search : g_models[kind].searches)
    {
        int effect = TrackFX_AddByName(track, search, false, -1);
        if (effect < 0)
        {
            continue;
        }
        // REAPER can find something else, or a JSFX whose file is gone.
        Equalizer equalizer = {};
        DescribeEq(&equalizer, track, effect);
        if (equalizer.kind == kind && equalizer.bandCount > 0)
        {
            return effect;
        }
        TrackFX_Delete(track, effect);
    }
    return -1;
}

int InsertEq(MediaTrack* track, int kind)
{
    Undo_BeginBlock2(0);
    int effect = AddEffect(track, kind);
    if (effect >= 0)
    {
        TrackFX_SetEnabled(track, effect, false);                // it can be heard while the bands change
        TrackFX_SetPresetByIndex(track, effect, FACTORY_PRESET); // the user can have another default
        Equalizer equalizer = {};
        DescribeEq(&equalizer, track, effect);
        int addedCount = kind == EQ_REAEQ ? START_BAND_COUNT + 1 - equalizer.bandCount : 0;
        for (int i = 0; i < addedCount && equalizer.kind == EQ_REAEQ; i++)
        {
            EqControl added = {track, effect, &equalizer, equalizer.bandCount - 1, EQ_ON};
            AddBand(&added);
            DescribeEq(&equalizer, track, effect);
        }
        int bandCount = kind == EQ_REAEQ ? equalizer.bandCount - 1 : equalizer.bandCount;
        for (int i = 0; i < std::min(START_BAND_COUNT, bandCount); i++)
        {
            EqControl band = {track, effect, &equalizer, i, EQ_ON};
            SetStartBand(&band, &g_start_bands[i]);
        }
        TrackFX_SetEnabled(track, effect, true);
    }
    Undo_EndBlock2(0, "Insert EQ", effect >= 0 ? UNDO_STATE_FX : 0);
    return effect;
}

} // namespace ReaMCULive
