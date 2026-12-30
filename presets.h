#pragma once
#include "i18n.h"
#include <wchar.h>

typedef struct Builtin {
    const wchar_t *spec; /* As stored in the config. */
    const wchar_t *resource; /* RCDATA name in presets.rc. */
    const char *chunk; /* Shown in error messages. */
    const wchar_t *label;
} Builtin;

/* Same order as OVERLAY_CMD_SCRIPT_PATROL.. */
static const Builtin OVERLAY_BUILTINS[] = {
    {L"builtin:patrol", L"PATROL", "patrol.lua", TXT_PRESET_PATROL},
    {L"builtin:wander", L"WANDER", "wander.lua", TXT_PRESET_WANDER},
    {L"builtin:bounce", L"BOUNCE", "bounce.lua", TXT_PRESET_BOUNCE},
    {L"builtin:follow", L"FOLLOW", "follow.lua", TXT_PRESET_FOLLOW},
    {L"builtin:flee", L"FLEE", "flee.lua", TXT_PRESET_FLEE},
    {L"builtin:look", L"LOOK", "look.lua", TXT_PRESET_LOOK},
};
#define BUILTIN_COUNT ((int)(sizeof(OVERLAY_BUILTINS) / sizeof(OVERLAY_BUILTINS[0])))

static inline const Builtin *find_builtin(const wchar_t *spec)
{
    for (int i = 0; spec && i < BUILTIN_COUNT; ++i) {
        if (wcscmp(spec, OVERLAY_BUILTINS[i].spec) == 0) return &OVERLAY_BUILTINS[i];
    }
    return NULL;
}

static inline const wchar_t *file_part(const wchar_t *path)
{
    const wchar_t *slash = wcsrchr(path, L'\\');
    const wchar_t *fwd = wcsrchr(path, L'/');
    if (fwd > slash) slash = fwd;
    return slash ? slash + 1 : path;
}
