/*
** reaper_csurf
** Copyright (C) 2006-2008 Cockos Incorporated
** License: LGPL.
*/

#include "csurf.h"
#include "resource.h"

#include <stdio.h>
#include <string.h>

// The build generates this list of the REAPER API functions that the sources use.
#include "reaper_api_wants.h"
#define REAPERAPI_MINIMAL
#define REAPERAPI_IMPLEMENT
#include <reaper_plugin_functions.h>

#define LOCALIZE_IMPORT_PREFIX "csurf_"
#include <WDL/localize/localize-import.h>
#include <WDL/localize/localize.h>

// The sources check for these before they call them.
static bool IsOptional(const char* name)
{
    return !strcmp(name, "GetFocusedFX2")          // for versions before REAPER 7
        || !strcmp(name, "GetTouchedOrFocusedFX"); // since REAPER 7
}

// Globals, since REAPERAPI_LoadAPI passes only a name to its callback and returns only the number of failures.
static void* (*getReaperFunction)(const char*) = nullptr;
static const char* missingFunction = nullptr;

static void* ImportFunction(const char* name)
{
    void* function = getReaperFunction(name);
    if (!function && !missingFunction && !IsOptional(name))
    {
        missingFunction = name;
    }
    return function;
}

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
    {
        ShowConsoleMsg(message);
    }
    else
    {
        fputs(message, stderr);
    }
}

static bool LoadApi(void* (*getFunction)(const char*))
{
    if (!getFunction)
    {
        return false;
    }

    getReaperFunction = getFunction;
    missingFunction = nullptr;
    REAPERAPI_LoadAPI(ImportFunction);
    if (missingFunction)
    {
        ReportLoadError("missing API function", missingFunction);
        return false;
    }
    return true;
}

static bool LoadProjectOffset(int* offset, const char* name, int expectedSize)
{
    int size = 0;
    *offset = projectconfig_var_getoffs(name, &size);
    if (*offset && size == expectedSize)
    {
        return true;
    }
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
    // NOLINTNEXTLINE(bugprone-unchecked-string-to-number-conversion): an unreadable version counts as 0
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
    {
        return false;
    }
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
