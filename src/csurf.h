#pragma once

#include <WDL/wdltypes.h>
//
#include <reaper_plugin.h>

namespace ReaMCULive
{

// Where to find the REAPER settings that the surfaces follow. The offsets are
// for projectconfig_var_addr().
struct HostConfig
{
    int* surfaceRate; // updates per second
    int timeMode;
    int timeMode2;
    int timeOffset;
    int measureOffset;
    int metronome;
};

extern HostConfig g_host_config;
extern REAPER_PLUGIN_HINSTANCE g_hInst; // used for dialogs

extern reaper_csurf_reg_t csurf_mcu_reg;
extern reaper_csurf_reg_t csurf_mcuex_reg;

void RegisterAPI();

midi_Output* CreateThreadedMIDIOutput(midi_Output* output); // returns null on null

} // namespace ReaMCULive
