#ifndef YAGP_APP_H
#define YAGP_APP_H

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <stdbool.h>
#include <stdint.h>

#include "dx11_renderer.h"

typedef struct Overlay Overlay;
typedef struct Group Group;

/* Mutable desktop state owned by the engine's window thread. */
typedef struct App {
    HINSTANCE instance;
    HWND events; /* Engine-owned hidden window, independent of the tray. */
    HANDLE wakeup;
    const struct AppUI *ui;
    RenderDevice *device;
    Overlay *overlays; /* Singly linked list, in creation order. */
    Group *groups; /* Group list, in creation order. */
    uint64_t next_uid; /* Source of stable config ids (overlays and groups). */
    bool shutting_down;
    unsigned borrowed; /* A synchronous call or WndProc holds engine-owned pointers. */
    int64_t qpc_freq;
    wchar_t cache_dir[MAX_PATH]; /* %LOCALAPPDATA%\YAGP\cache; empty = do not write. */
    int next_overlay_id; /* Source of Overlay.id (yagp.id), never reused in a run. */
} App;

#ifdef YAGP_RUNTIME
extern App *yagp_runtime;
#define g_app (*yagp_runtime)
#else
extern App g_app; /* Standalone unit-test fixture. */
#endif

int64_t app_now(void);
/* Allocates a stable, never-reused-in-this-config id. */
uint64_t app_uid_alloc(void);
uint64_t app_storage_id(const wchar_t *package, const wchar_t *image);
void app_changed(void);
int64_t app_deadline(void);
struct OverlayConfig;
bool app_add_character(const struct OverlayConfig *cfg, uint64_t *id);
void app_link_overlay(Overlay *o);
/* Unlinks and frees o. o must not be touched afterwards. */
void app_remove_overlay(Overlay *o);
/* Keep animations running while a nested modal loop (menu, drag, dialog) blocks ours. */
void app_modal_begin(void);
void app_modal_end(void);
bool app_notify(const wchar_t *title, const wchar_t *text);

#define APP_SCALE_MIN 5
#define APP_SCALE_MAX 250
void app_error(const wchar_t *fmt, const wchar_t *arg);

/* Private adapter for the built-in CLI. Embedders never need a tray. */
typedef struct AppUI {
    void (*changed)(void);
    void (*removing)(Overlay *);
    void (*modal_begin)(void);
    void (*modal_end)(void);
    bool (*notify)(const wchar_t *, const wchar_t *);
    void (*error)(const wchar_t *, const wchar_t *);
    void (*context_menu)(Overlay *, int, int);
} AppUI;

#endif
