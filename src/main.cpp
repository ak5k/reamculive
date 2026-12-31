/*
** reaper_csurf
** Copyright (C) 2006-2008 Cockos Incorporated
** License: LGPL.
*/

#include "csurf.h"
#include "resource.h"

#include <stdio.h>

#define REAPERAPI_IMPLEMENT
#include <reaper_plugin_functions.h>

#define LOCALIZE_IMPORT_PREFIX "csurf_"
#include <WDL/localize/localize-import.h>
#include <WDL/localize/localize.h>

#define REQUIRED_API(name) {(void**)&name, #name}
#define OPTIONAL_API(name) {(void**)&name, #name}

struct ApiImport
{
    void** pointer;
    const char* name;
};

static void ReportLoadError(const char* problem, const char* name)
{
    char message[256] = "";
    snprintf(
        message,
        sizeof(message),
        "ReaMCULive is not loaded: %s \"%s\". REAPER 6.76 or later is "
        "required.\n",
        problem,
        name
    );
    if (ShowConsoleMsg)
        ShowConsoleMsg(message);
    else
        fputs(message, stderr);
}

static bool LoadApi(void* (*getFunction)(const char*))
{
    if (!getFunction)
        return false;

    // reaperapi-funcs.sh reports functions that are missing here.
    const ApiImport imports[] = {
        REQUIRED_API(ShowConsoleMsg), // first, so that it can report the others
        REQUIRED_API(CSurf_NumTracks),
        REQUIRED_API(CSurf_OnArrow),
        REQUIRED_API(CSurf_OnMuteChange),
        REQUIRED_API(CSurf_OnPanChange),
        REQUIRED_API(CSurf_OnRewFwd),
        REQUIRED_API(CSurf_OnSelectedChange),
        REQUIRED_API(CSurf_OnSendPanChange),
        REQUIRED_API(CSurf_OnSendVolumeChange),
        REQUIRED_API(CSurf_OnSoloChange),
        REQUIRED_API(CSurf_OnVolumeChange),
        REQUIRED_API(CSurf_ResetAllCachedVolPanStates),
        REQUIRED_API(CSurf_SetSurfaceMute),
        REQUIRED_API(CSurf_SetSurfacePan),
        REQUIRED_API(CSurf_SetSurfaceSolo),
        REQUIRED_API(CSurf_SetSurfaceVolume),
        REQUIRED_API(CSurf_TrackFromID),
        REQUIRED_API(CSurf_TrackToID),
        REQUIRED_API(CreateMIDIInput),
        REQUIRED_API(CreateMIDIOutput),
        REQUIRED_API(CreateTrackSend),
        REQUIRED_API(DB2SLIDER),
        REQUIRED_API(DeleteExtState),
        REQUIRED_API(EnumProjects),
        REQUIRED_API(GetAppVersion),
        REQUIRED_API(GetCursorPosition),
        REQUIRED_API(GetExtState),
        REQUIRED_API(GetMIDIInputName),
        REQUIRED_API(GetMIDIOutputName),
        REQUIRED_API(GetNumMIDIInputs),
        REQUIRED_API(GetNumMIDIOutputs),
        REQUIRED_API(GetNumTracks),
        REQUIRED_API(GetPlayPosition),
        REQUIRED_API(GetPlayState),
        REQUIRED_API(GetProjExtState),
        REQUIRED_API(GetSelectedTrack),
        REQUIRED_API(GetSelectedTrack2),
        REQUIRED_API(GetTrack),
        REQUIRED_API(GetTrackGUID),
        REQUIRED_API(GetTrackName),
        REQUIRED_API(GetTrackNumSends),
        REQUIRED_API(GetTrackSendInfo_Value),
        REQUIRED_API(GetTrackSendUIVolPan),
        REQUIRED_API(GetTrackUIVolPan),
        REQUIRED_API(Main_OnCommand),
        REQUIRED_API(SLIDER2DB),
        REQUIRED_API(SetExtState),
        REQUIRED_API(SetOnlyTrackSelected),
        REQUIRED_API(SetProjExtState),
        REQUIRED_API(SetTrackSendInfo_Value),
        REQUIRED_API(SoloAllTracks),
        REQUIRED_API(TimeMap2_timeToBeats),
        REQUIRED_API(TrackFX_AddByName),
        REQUIRED_API(TrackFX_Delete),
        REQUIRED_API(TrackFX_EndParamEdit),
        REQUIRED_API(TrackFX_GetChainVisible),
        REQUIRED_API(TrackFX_GetCount),
        REQUIRED_API(TrackFX_GetEQParam),
        REQUIRED_API(TrackFX_GetEnabled),
        REQUIRED_API(TrackFX_GetFXGUID),
        REQUIRED_API(TrackFX_GetFXName),
        REQUIRED_API(TrackFX_GetFloatingWindow),
        REQUIRED_API(TrackFX_GetFormattedParamValue),
        REQUIRED_API(TrackFX_GetNamedConfigParm),
        REQUIRED_API(TrackFX_GetNumParams),
        REQUIRED_API(TrackFX_GetOffline),
        REQUIRED_API(TrackFX_GetOpen),
        REQUIRED_API(TrackFX_GetParamEx),
        REQUIRED_API(TrackFX_GetParamName),
        REQUIRED_API(TrackFX_GetParamNormalized),
        REQUIRED_API(TrackFX_GetParameterStepSizes),
        REQUIRED_API(TrackFX_SetEQParam),
        REQUIRED_API(TrackFX_SetEnabled),
        REQUIRED_API(TrackFX_SetNamedConfigParm),
        REQUIRED_API(TrackFX_SetParam),
        REQUIRED_API(TrackFX_SetParamNormalized),
        REQUIRED_API(TrackFX_SetPresetByIndex),
        REQUIRED_API(TrackFX_Show),
        REQUIRED_API(TrackList_UpdateAllExternalSurfaces),
        REQUIRED_API(Track_GetPeakInfo),
        REQUIRED_API(Undo_BeginBlock2),
        REQUIRED_API(Undo_EndBlock2),
        REQUIRED_API(ValidatePtr2),
        REQUIRED_API(format_timestr_pos),
        REQUIRED_API(get_config_var),
        REQUIRED_API(guidToString),
        REQUIRED_API(kbd_OnMidiEvent),
        REQUIRED_API(plugin_register),
        REQUIRED_API(projectconfig_var_addr),
        REQUIRED_API(projectconfig_var_getoffs),
        REQUIRED_API(realloc_cmd_ptr),
        REQUIRED_API(stringToGuid),
        REQUIRED_API(time_precise),
    };

    for (const ApiImport& import : imports)
    {
        *import.pointer = getFunction(import.name);
        if (!*import.pointer)
        {
            ReportLoadError("missing API function", import.name);
            return false;
        }
    }

    // The sources check for these before they call them.
    const ApiImport optionalImports[] = {
        OPTIONAL_API(GetFocusedFX2),         // for versions before REAPER 7
        OPTIONAL_API(GetTouchedOrFocusedFX), // since REAPER 7
        OPTIONAL_API(TrackFX_GetParamFromIdent),
    };
    for (const ApiImport& import : optionalImports)
        *import.pointer = getFunction(import.name);
    return true;
}

static bool LoadProjectOffset(int* offset, const char* name, int expectedSize)
{
    int size = 0;
    *offset = projectconfig_var_getoffs(name, &size);
    if (*offset && size == expectedSize)
        return true;
    ReportLoadError("missing project setting", name);
    return false;
}

static bool LoadHostConfig(ReaMCULive::HostConfig* config)
{
    int size = 0;
    config->surfaceRate = (int*)get_config_var("csurfrate", &size);
    if (!config->surfaceRate || size != sizeof(int))
    {
        ReportLoadError("missing setting", "csurfrate");
        return false;
    }
    return LoadProjectOffset(&config->timeMode, "projtimemode", sizeof(int))
        && LoadProjectOffset(&config->timeMode2, "projtimemode2", sizeof(int))
        && LoadProjectOffset(&config->timeOffset, "projtimeoffs", sizeof(double))
        && LoadProjectOffset(&config->measureOffset, "projmeasoffs", sizeof(int))
        && LoadProjectOffset(&config->metronome, "projmetroen", sizeof(int));
}

// Without these functions the texts stay in English.
static void ImportLocalization(void* (*getFunction)(const char*))
{
    *(void**)&importedLocalizeFunc = getFunction("__localizeFunc");
    *(void**)&importedLocalizeMenu = getFunction("__localizeMenu");
    *(void**)&importedLocalizePrepareDialog = getFunction("__localizePrepareDialog");
    *(void**)&importedLocalizeInitializeDialog = getFunction("__localizeInitializeDialog");
}

static bool IsVersionSupported(const char* version)
{
    int major = 0;
    int minor = 0;
    sscanf(version, "%d.%d", &major, &minor);
    return major > 6 || (major == 6 && minor >= 76);
}

// Reports what is missing where it can.
static bool CanStart(reaper_plugin_info_t* rec)
{
    if (rec->caller_version != REAPER_PLUGIN_VERSION)
    {
        ReportLoadError("unknown", "reaper_plugin_info_t"); // not in the console, as GetFunc can be elsewhere
        return false;
    }
    if (!LoadApi(rec->GetFunc))
        return false;
    if (!IsVersionSupported(GetAppVersion()))
    {
        ReportLoadError("unsupported version", GetAppVersion());
        return false;
    }
    return LoadHostConfig(&ReaMCULive::g_host_config);
}

extern "C"
{
    REAPER_PLUGIN_DLL_EXPORT int REAPER_PLUGIN_ENTRYPOINT(REAPER_PLUGIN_HINSTANCE hInstance, reaper_plugin_info_t* rec)
    {
        if (!rec) // REAPER unloads the plug-in
            return 0;

        // Stays loaded but idle when it can't start: REAPER 7.86 crashes on quit after
        // an entry point returned 0.
        if (!CanStart(rec))
            return 1;

        ReaMCULive::g_hInst = hInstance;
        ImportLocalization(rec->GetFunc);

        rec->Register("csurf", &ReaMCULive::csurf_mcu_reg);
        rec->Register("csurf", &ReaMCULive::csurf_mcuex_reg);
        ReaMCULive::RegisterAPI();
        return 1;
    }
}

#ifndef _WIN32 // MAC resources
// SWELL's dialog macros leave the last fields of its structs out.
#pragma GCC diagnostic ignored "-Wmissing-field-initializers"
#include <WDL/swell/swell-dlggen.h>
//
#include "res.rc_mac_dlg"
#undef BEGIN
#undef END
#include <WDL/swell/swell-menugen.h>
//
#include "res.rc_mac_menu"
#endif
