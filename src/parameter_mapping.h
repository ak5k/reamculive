#pragma once

#define MAPPING_NUMBER_COUNT 64 // the eight pages that have a button

namespace ReaMCULive
{

enum
{
    CONTROL_FADER,
    CONTROL_ENCODER,
    CONTROL_COUNT,
};

// The parameters that the user has put on the faders and V-Pots of plug-in mode,
// for all instances of one plug-in. The numbers of the controls go on over the
// pages, so 8 is the first strip of page 2.
struct ParameterMapping
{
    int parameters[CONTROL_COUNT][MAPPING_NUMBER_COUNT]; // REAPER's numbers, or -1
};

// The identifier is the fx_ident of the plug-in.
void LoadMapping(ParameterMapping* mapping, const char* identifier);

// Keeps the mapping also after REAPER closes.
void SaveMapping(const ParameterMapping* mapping, const char* identifier);

// Returns -1 when nothing is mapped, also for a control or number that doesn't exist.
int GetMappedParameter(const ParameterMapping* mapping, int control, int number);

// Returns the highest number that is mapped, of a fader or a V-Pot, or -1.
int GetLastMappedNumber(const ParameterMapping* mapping);

} // namespace ReaMCULive
