/*
** reaper_csurf
** Copyright (C) 2006-2008 Cockos Incorporated
** License: LGPL.
** Changed by ak5k since 2023, see NOTICE.
*/

#include <load_reaper_api.h>

#include "csurf.h"
#include "resource.h"

#define LOCALIZE_IMPORT_PREFIX "csurf_"
#include <WDL/localize/localize-import.h>
#include <WDL/localize/localize.h>

static void ReportMissingSetting(const char* name)
{
    char reason[128] = "";
    snprintf(reason, sizeof(reason), "this version of REAPER doesn't have the setting \"%s\"", name);
    ReportLoadFailure("ReaMCULive", reason);
}

static bool LoadProjectOffset(int* offset, const char* name, int expectedSize)
{
    int size = 0;
    *offset = projectconfig_var_getoffs(name, &size);
    if (*offset && size == expectedSize)
    {
        return true;
    }
    ReportMissingSetting(name);
    return false;
}

static bool LoadHostConfig(ReaMCULive::HostConfig* config)
{
    int size = 0;
    config->surfaceRate = (int*)get_config_var("csurfrate", &size);
    if (!config->surfaceRate || size != sizeof(int))
    {
        ReportMissingSetting("csurfrate");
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
    // NOLINTNEXTLINE(bugprone-unchecked-string-to-number-conversion): an unreadable version counts as 0
    sscanf(version, "%d.%d", &major, &minor);
    return major > 6 || (major == 6 && minor >= 76);
}

// Reports what is missing where it can.
static bool CanStart(reaper_plugin_info_t* rec)
{
    if (rec->caller_version != REAPER_PLUGIN_VERSION)
    {
        // Not in the console, as GetFunc can be elsewhere
        ReportLoadFailure("ReaMCULive", "it is made for another version of REAPER's plug-in interface");
        return false;
    }
    // The first is for versions before REAPER 7, and the other exists since then.
    if (!LoadReaperApi("ReaMCULive", rec->GetFunc, {"GetFocusedFX2", "GetTouchedOrFocusedFX"}))
    {
        return false;
    }
    if (!IsVersionSupported(GetAppVersion()))
    {
        char reason[128] = "";
        snprintf(reason, sizeof(reason), "it needs REAPER 6.76 or later, but this is %s", GetAppVersion());
        ReportLoadFailure("ReaMCULive", reason);
        return false;
    }
    return LoadHostConfig(&ReaMCULive::g_host_config);
}

extern "C"
{
REAPER_PLUGIN_DLL_EXPORT int REAPER_PLUGIN_ENTRYPOINT(REAPER_PLUGIN_HINSTANCE hInstance, reaper_plugin_info_t* rec)
{
    if (!rec) // REAPER unloads the plug-in
    {
        return 0;
    }

    // Stays loaded but idle when it can't start: REAPER 7.86 crashes on quit after
    // an entry point returned 0.
    if (!CanStart(rec))
    {
        return 1;
    }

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
// As the generated file has them, but in parentheses for clang-tidy
#define SWELL_DLG_FLAGS_AUTOGEN        (SWELL_DLG_WS_FLIPPED | SWELL_DLG_WS_NOAUTOSIZE)
#define SET_IDD_SURFACEEDIT_MCU_STYLE  (SWELL_DLG_FLAGS_AUTOGEN | SWELL_DLG_WS_CHILD)
#define SET_IDD_SURFACEEDIT_MCU1_STYLE (SWELL_DLG_FLAGS_AUTOGEN | SWELL_DLG_WS_CHILD)
#include "res.rc_mac_dlg"
#undef BEGIN
#undef END
#include <WDL/swell/swell-menugen.h>
//
#include "res.rc_mac_menu"
#endif
