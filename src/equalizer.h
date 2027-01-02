#pragma once

#include <WDL/wdltypes.h>
//
#include <reaper_plugin.h>

// What the extension knows about the EQs that it supports: how to find and
// insert them, and what the parameters of their bands mean. Everybody else asks
// for "control n of band b". Bands are counted from 0.

#define EQ_BAND_MAX      24   // of the EQs with a fixed number of bands
#define EQ_TEXT_SIZE     16   // of the buffers for texts, which have up to 6 characters
#define EQ_GAIN_RANGE_DB 12.0 // the controls go from minus to plus this
#define IDENTIFIER_SIZE  4096 // of the buffers for fx_ident, which starts with a path

namespace ReaMCULive
{

enum
{
    EQ_NONE,
    EQ_REAEQ,
    EQ_PRO_Q_4,
    EQ_REEQ2,
    EQ_KIND_COUNT,
};

// The controls of a band, in the order of the V-Pots. The parameters after them
// are only for switching a band or its dynamics on.
// NOLINTNEXTLINE(readability-enum-initial-value): the count is the number of those with a control
enum
{
    EQ_FREQUENCY,
    EQ_GAIN,
    EQ_Q,
    EQ_TYPE,
    EQ_SLOPE,
    EQ_DYNAMIC_RANGE,
    EQ_THRESHOLD,
    EQ_ON,
    EQ_CONTROL_COUNT,
    EQ_USED = EQ_CONTROL_COUNT,
    EQ_DYNAMICS_ON,
    EQ_DYNAMICS_MANUAL,
    EQ_PARAMETER_COUNT,
};

// One effect, as DescribeEq() found it. It is out of date when the effect has
// another number of parameters, such as after adding a band to ReaEQ.
struct Equalizer
{
    int kind;                                          // EQ_NONE when the effect is not a supported EQ
    int parameterCount;                                // of the effect, or 0 while it is offline
    int bandCount;                                     // that can be chosen, used or not, or 0 while it is offline
    short parameters[EQ_BAND_MAX][EQ_PARAMETER_COUNT]; // REAPER's numbers, or -1; not for ReaEQ
};

struct EqControl
{
    MediaTrack* track;
    int effect;
    const Equalizer* equalizer;
    int band;
    int id; // EQ_FREQUENCY to EQ_ON
};

const char* GetEqKindName(int kind);

// Whether the fx_ident is the one of a supported EQ
bool IsEqIdentifier(const char* identifier);

void DescribeEq(Equalizer* equalizer, MediaTrack* track, int effect);

// Returns the first supported EQ on the track, or -1.
int FindEq(MediaTrack* track);

// Adds the EQ after the other effects, with eight bands that don't change the
// sound, as one undo step. Returns its index, or -1 when it is not installed.
int InsertEq(MediaTrack* track, int kind);

// Whether the control does something, such as not the gain of a cut. An unused
// band has only EQ_ON.
bool HasEqControl(const EqControl* control);

// The number of the parameter in REAPER, or -1 when the control is not one
int GetEqParameter(const EqControl* control);

// Between 0 and 1, for lights and faders; a gain or range of 0 dB is at 0.5.
double GetEqPosition(const EqControl* control);

void GetEqControlName(const EqControl* control, char text[EQ_TEXT_SIZE]);
void GetEqText(const EqControl* control, char text[EQ_TEXT_SIZE]);

// The position is as in GetEqPosition().
void SetEqGain(const EqControl* control, double position);

// Turning up EQ_ON adds an unused band, as a bell at 0 dB.
void TurnEqControl(const EqControl* control, int steps);

} // namespace ReaMCULive
