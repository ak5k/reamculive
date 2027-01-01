#include "parameter_mapping.h"
#include "equalizer.h"

#include <ctype.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <reaper_plugin_functions.h>

#define SECTION           "mculive_fx_mapping"
#define MAPPING_TEXT_SIZE 2048 // 128 entries of up to 15 characters, such as "v63:2147483647 "

namespace ReaMCULive
{

// The text of a mapping is such as "f0:4 v0:4 v2:9".
static const char g_control_letters[CONTROL_COUNT] = {'f', 'v'};

// Returns -1 when no number is there, or a too large one.
static int ReadNumber(const char** text)
{
    if (!isdigit((unsigned char)**text))
    {
        return -1;
    }
    char* end = nullptr;
    long long number = strtoll(*text, &end, 10);
    *text = end;
    return number > INT_MAX ? -1 : (int)number;
}

// Reads one such as "f0:4", up to a space or the end.
static void ReadEntry(ParameterMapping* mapping, const char* text)
{
    int control = 0;
    while (control < CONTROL_COUNT && *text != g_control_letters[control])
    {
        control++;
    }
    if (control == CONTROL_COUNT)
    {
        return;
    }
    text++;
    int number = ReadNumber(&text);
    if (number < 0 || number >= MAPPING_NUMBER_COUNT || *text != ':')
    {
        return;
    }
    text++;
    int parameter = ReadNumber(&text);
    if (parameter >= 0 && (*text == 0 || *text == ' '))
    {
        mapping->parameters[control][number] = parameter;
    }
}

// REAPER keeps each entry as a line of an ini file, and loses some keys when it
// starts again: those with a "=" or a line break, and those with a space, tab, ";"
// or "[" at an end. This also replaces a few that it would keep.
static void GetKey(const char* identifier, char key[IDENTIFIER_SIZE])
{
    snprintf(key, IDENTIFIER_SIZE, "%s", identifier);
    for (int i = 0; key[i]; i++)
    {
        bool isAtEdge = i == 0 || !key[i + 1];
        if (key[i] == '=' || (unsigned char)key[i] < ' ' || (isAtEdge && strchr(" ;[", key[i])))
        {
            key[i] = '_';
        }
    }
}

void LoadMapping(ParameterMapping* mapping, const char* identifier)
{
    char key[IDENTIFIER_SIZE] = "";
    GetKey(identifier, key);
    memset(mapping, 0xff, sizeof(*mapping));
    const char* text = GetExtState(SECTION, key);
    while (*text)
    {
        ReadEntry(mapping, text);
        text += strcspn(text, " ");
        text += strspn(text, " ");
    }
}

void SaveMapping(const ParameterMapping* mapping, const char* identifier)
{
    char key[IDENTIFIER_SIZE] = "";
    GetKey(identifier, key);
    char text[MAPPING_TEXT_SIZE] = "";
    int size = 0;
    for (int control = 0; control < CONTROL_COUNT; control++)
    {
        for (int i = 0; i < MAPPING_NUMBER_COUNT; i++)
        {
            int parameter = mapping->parameters[control][i];
            if (parameter < 0)
            {
                continue;
            }
            const char* separator = size > 0 ? " " : "";
            size += snprintf(
                text + size,
                sizeof(text) - size,
                "%s%c%d:%d",
                separator,
                g_control_letters[control],
                i,
                parameter
            );
        }
    }
    if (size > 0)
    {
        SetExtState(SECTION, key, text, true);
    }
    else
    {
        DeleteExtState(SECTION, key, true);
    }
}

int GetMappedParameter(const ParameterMapping* mapping, int control, int number)
{
    if (control < 0 || control >= CONTROL_COUNT || number < 0 || number >= MAPPING_NUMBER_COUNT)
    {
        return -1;
    }
    return mapping->parameters[control][number];
}

int GetLastMappedNumber(const ParameterMapping* mapping)
{
    int last = MAPPING_NUMBER_COUNT - 1;
    while (last >= 0 && mapping->parameters[CONTROL_FADER][last] < 0 && mapping->parameters[CONTROL_ENCODER][last] < 0)
    {
        last--;
    }
    return last;
}

} // namespace ReaMCULive
