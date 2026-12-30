#pragma once
#include "app.h"

typedef struct Cli {
    HINSTANCE instance;
    HWND tray_hwnd; /* Hidden owner window for the tray icon and menus. */
    HICON tray_icon;
    UINT msg_taskbar_created;
    int modal_depth; /* >0 while a menu, dialog or drag runs its own loop. */
    bool persist; /* false after the user deleted %APPDATA%\YAGP. */
    /* The open-file dialog runs in a short-lived helper process (yagp_cli.exe --pick)
     * so the shell DLLs and extensions it pulls in never enter this process. */
    HANDLE pick_process; /* Running helper, or NULL. */
    DWORD pick_pid;
    uint64_t pick_id; /* Matches the helper's result message; 0 once consumed. */
    int pick_kind; /* PickKind */
    Overlay *pick_target; /* Overlay to replace, or NULL. */
} Cli;
extern Cli g_cli;

/* Shows a popup menu owned by the tray window and returns the chosen command (0 = none). */
UINT app_track_menu(HMENU menu, int x, int y);
typedef enum PickKind {
    PICK_ADD,
    PICK_REPLACE,
    PICK_SCRIPT,
    PICK_NEW_SCRIPT,
    PICK_LOG_DIR,
    PICK_GROUP,
    PICK_GROUP_CREATE
} PickKind;
/* Opens the file dialog in a helper process and returns immediately. Results
 * arrive later: PICK_ADD adds every chosen file, PICK_REPLACE replaces target,
 * PICK_SCRIPT binds the chosen .lua file to target, PICK_LOG_DIR enables
 * logging in the chosen folder. PICK_GROUP_CREATE saves a template compose
 * file to the chosen path. */
void app_pick_files(PickKind kind, Overlay *target);
/* Save dialog in the helper process: writes the built-in preset `resource`
 * (RCDATA name) to the chosen file, opens it in an editor, and binds it to
 * target once the result arrives (PICK_NEW_SCRIPT). */
void app_new_script(Overlay *target, const wchar_t *resource, const wchar_t *file_name);

/* Modal "hex colour + tolerance" prompt. Returns false on cancel. */
bool app_prompt_color_key(uint32_t *rgb, int *tolerance);

/* Modal slider (APP_SCALE_MIN..MAX %). preview is called on every change; on
 * cancel it is called once more with the original value. */
bool app_prompt_scale(int *pct, void (*preview)(int pct, void *ctx), void *ctx);

/* Per-overlay menu commands; the tray menu offsets them by index * OVERLAY_CMD_SPAN. */
enum {
    OVERLAY_CMD_PAUSE = 1,
    OVERLAY_CMD_REPLACE,
    OVERLAY_CMD_TOPMOST,
    OVERLAY_CMD_LOCK,
    OVERLAY_CMD_CLICKTHROUGH,
    OVERLAY_CMD_RECENTER,
    OVERLAY_CMD_REMOVE,
    OVERLAY_CMD_COLOR_KEY, /* Prompt for hex colour + tolerance. */
    OVERLAY_CMD_COLOR_KEY_CORNER, /* Key the top-left pixel's colour. */
    OVERLAY_CMD_COLOR_KEY_OFF,
    OVERLAY_CMD_SCALE, /* Slider dialog, APP_SCALE_MIN..MAX %. */
    OVERLAY_CMD_SCRIPT_NONE,
    OVERLAY_CMD_SCRIPT_PATROL, /* Built-in presets, in OVERLAY_BUILTINS order. */
    OVERLAY_CMD_SCRIPT_WANDER,
    OVERLAY_CMD_SCRIPT_BOUNCE,
    OVERLAY_CMD_SCRIPT_FOLLOW,
    OVERLAY_CMD_SCRIPT_FLEE,
    OVERLAY_CMD_SCRIPT_LOOK,
    OVERLAY_CMD_SCRIPT_FILE, /* Pick a .lua file in the helper process. */
    OVERLAY_CMD_SCRIPT_RELOAD,
    OVERLAY_CMD_SCRIPT_NEW_PATROL, /* New .lua file from a preset, OVERLAY_BUILTINS order. */
    OVERLAY_CMD_SCRIPT_NEW_WANDER,
    OVERLAY_CMD_SCRIPT_NEW_BOUNCE,
    OVERLAY_CMD_SCRIPT_NEW_FOLLOW,
    OVERLAY_CMD_SCRIPT_NEW_FLEE,
    OVERLAY_CMD_SCRIPT_NEW_LOOK,
    OVERLAY_CMD_HIDE, /* Toggle: hide (keep in the tray) / show again. */
    OVERLAY_CMD_LEADER_NONE,
    OVERLAY_CMD_HITBOX,
    OVERLAY_CMD_PREVIEW = 32, /* + clip index */
    OVERLAY_CMD_SPAN = 64
};

#define OVERLAY_LEADER_CMD_BASE 2000000u

void overlay_leader_command(UINT cmd);
void overlay_build_menu(const Overlay *o, HMENU menu, UINT base);
void overlay_command(Overlay *o, UINT cmd);
void cli_context_menu(Overlay *o, int x, int y);
