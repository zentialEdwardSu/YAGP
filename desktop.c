#include "desktop.h"
#include "app.h"
#include "edges.h"
#include "media.h"
#include "overlay.h"

#include <dwmapi.h>
#include <string.h>
#include "lauxlib.h"
#include "lua.h"

/* Snapshots are shared by all Lua states on the engine's UI thread. */
#define WINDOW_LIMIT 128
typedef struct ApplicationWindow {
    HWND hwnd;
    DWORD pid;
    RECT outer, client;
    bool minimized, foreground, has_client;
} ApplicationWindow;
typedef struct WindowList {
    ApplicationWindow items[WINDOW_LIMIT];
    int count;
    HWND foreground;
} WindowList;

static struct {
    WindowList windows;
    int64_t next_windows, next_minute, next_media, next_peak;
    SYSTEMTIME local;
    MediaSample media;
    bool changed;
} desktop;

static BOOL CALLBACK collect_window(HWND hwnd, LPARAM param)
{
    WindowList *list = (WindowList *)param;
    if (!IsWindowVisible(hwnd) || hwnd == GetShellWindow() || hwnd == g_app.events) return TRUE;
    if (GetWindowLongPtrW(hwnd, GWL_EXSTYLE) & WS_EX_TOOLWINDOW) return TRUE;
    for (Overlay *o = g_app.overlays; o; o = o->next)
        if (o->hwnd == hwnd) return TRUE;
    DWORD cloaked = 0;
    if (SUCCEEDED(DwmGetWindowAttribute(hwnd, DWMWA_CLOAKED, &cloaked, sizeof(cloaked))) && cloaked) return TRUE;

    ApplicationWindow *w = &list->items[list->count];
    w->hwnd = hwnd;
    GetWindowThreadProcessId(hwnd, &w->pid);
    w->foreground = hwnd == list->foreground;
    w->minimized = IsIconic(hwnd) != FALSE;
    if (!w->minimized) {
        if (FAILED(DwmGetWindowAttribute(hwnd, DWMWA_EXTENDED_FRAME_BOUNDS, &w->outer, sizeof(w->outer))) &&
            !GetWindowRect(hwnd, &w->outer))
            return TRUE;
        if (IsRectEmpty(&w->outer)) return TRUE;
        if (GetClientRect(hwnd, &w->client)) {
            SetLastError(0);
            w->has_client = MapWindowPoints(hwnd, NULL, (POINT *)&w->client, 2) != 0 || GetLastError() == 0;
        }
    }
    return ++list->count < WINDOW_LIMIT;
}

static void refresh_windows(int64_t now)
{
    if (now < desktop.next_windows) return;
    WindowList list = {0};
    list.foreground = GetForegroundWindow();
    DPI_AWARENESS_CONTEXT old = SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    EnumWindows(collect_window, (LPARAM)&list);
    if (old) SetThreadDpiAwarenessContext(old);
    if (list.count != desktop.windows.count ||
        memcmp(list.items, desktop.windows.items, sizeof(list.items[0]) * (size_t)list.count))
        desktop.changed = true;
    desktop.windows = list;
    desktop.next_windows = now + g_app.qpc_freq / 15;
}

static void integer(lua_State *L, const char *name, lua_Integer value)
{
    lua_pushinteger(L, value);
    lua_setfield(L, -2, name);
}

static void flag(lua_State *L, const char *name, bool value)
{
    lua_pushboolean(L, value);
    lua_setfield(L, -2, name);
}

static void rect(lua_State *L, const char *key, RECT r)
{
    lua_createtable(L, 0, 4);
    integer(L, "x", r.left);
    integer(L, "y", r.top);
    integer(L, "w", r.right - r.left);
    integer(L, "h", r.bottom - r.top);
    lua_setfield(L, -2, key);
}

static void edge(lua_State *L, int index, const char *key, bool vertical, LONG coordinate)
{
    RECT r = desktop.windows.items[index].outer;
    EdgeSpan spans[WINDOW_LIMIT + 1];
    spans[0].first = vertical ? r.top : r.left;
    spans[0].last = vertical ? r.bottom : r.right;
    int n = 1;
    for (int j = 0; j < index && n; ++j) {
        const ApplicationWindow *cover = &desktop.windows.items[j];
        if (cover->minimized) continue;
        RECT c = cover->outer;
        if (vertical && c.left <= coordinate && coordinate < c.right) n = edge_cut(spans, n, c.top, c.bottom);
        if (!vertical && c.top <= coordinate && coordinate < c.bottom) n = edge_cut(spans, n, c.left, c.right);
    }
    lua_createtable(L, n, 0);
    for (int j = 0; j < n; ++j) {
        lua_createtable(L, 0, 2);
        integer(L, "first", spans[j].first);
        integer(L, "last", spans[j].last);
        lua_rawseti(L, -2, j + 1);
    }
    lua_setfield(L, -2, key);
}

static int windows(lua_State *L)
{
    refresh_windows(app_now());
    lua_createtable(L, desktop.windows.count, 0);
    for (int i = 0; i < desktop.windows.count; ++i) {
        const ApplicationWindow *w = &desktop.windows.items[i];
        lua_createtable(L, 0, 6);
        integer(L, "id", (lua_Integer)(uintptr_t)w->hwnd);
        integer(L, "pid", w->pid);
        flag(L, "foreground", w->foreground);
        flag(L, "minimized", w->minimized);
        if (!w->minimized) {
            rect(L, "outer", w->outer);
            if (w->has_client) rect(L, "client", w->client);
            lua_createtable(L, 0, 4);
            edge(L, i, "top", false, w->outer.top);
            edge(L, i, "bottom", false, w->outer.bottom - 1);
            edge(L, i, "left", true, w->outer.left);
            edge(L, i, "right", true, w->outer.right - 1);
            lua_setfield(L, -2, "visible_edges");
        }
        lua_rawseti(L, -2, i + 1);
    }
    return 1;
}

static int local_time(lua_State *L)
{
    SYSTEMTIME t;
    GetLocalTime(&t);
    lua_createtable(L, 0, 7);
    integer(L, "year", t.wYear);
    integer(L, "month", t.wMonth);
    integer(L, "day", t.wDay);
    integer(L, "weekday", t.wDayOfWeek);
    integer(L, "hour", t.wHour);
    integer(L, "minute", t.wMinute);
    integer(L, "second", t.wSecond);
    return 1;
}

static void request_media(unsigned flags, int64_t now)
{
    unsigned due = 0;
    if ((flags & MEDIA_PLAYBACK) && now >= desktop.next_media) {
        desktop.next_media = now + g_app.qpc_freq / 2;
        due |= MEDIA_PLAYBACK;
    }
    if ((flags & MEDIA_PEAK) && now >= desktop.next_peak) {
        desktop.next_peak = now + g_app.qpc_freq / 30;
        due |= MEDIA_PEAK;
    }
    if (due) media_request(due, g_app.wakeup);
}

static int media(lua_State *L)
{
    static const char *names[] = {"unavailable", "none", "stopped", "paused", "playing"};
    request_media(MEDIA_PLAYBACK, app_now());
    PlaybackState status = media_snapshot().state;
    lua_createtable(L, 0, 3);
    lua_pushstring(L, names[status]);
    lua_setfield(L, -2, "status");
    flag(L, "available", status != MEDIA_UNAVAILABLE);
    flag(L, "playing", status == MEDIA_PLAYING);
    return 1;
}

static int peak(lua_State *L)
{
    request_media(MEDIA_PEAK, app_now());
    float value = media_snapshot().peak;
    if (value < 0)
        lua_pushnil(L);
    else
        lua_pushnumber(L, value);
    return 1;
}

static const char *checked_text(lua_State *L, int index, size_t max)
{
    size_t len;
    const char *s = luaL_checklstring(L, index, &len);
    if (len > max || memchr(s, 0, len)) luaL_argerror(L, index, "invalid string");
    return s;
}

static int host_state(lua_State *L)
{
    lua_pushstring(L, app_host_state(checked_text(L, 1, 256)));
    return 1;
}

static int read_state(lua_State *L)
{
    lua_pushstring(L, app_read_state(lua_touserdata(L, lua_upvalueindex(1)), checked_text(L, 1, 128)));
    return 1;
}

static int write_state(lua_State *L)
{
    const char *key = checked_text(L, 1, 128);
    const char *value = lua_isnil(L, 2) ? NULL : checked_text(L, 2, 4096);
    lua_pushboolean(L, app_write_state(lua_touserdata(L, lua_upvalueindex(1)), key, value));
    return 1;
}

void desktop_register(lua_State *L, void *ctx)
{
    static const luaL_Reg bindings[] = {
        {"host_state", host_state}, {"windows", windows},       {"local_time", local_time},  {"media", media},
        {"audio_peak", peak},       {"load_state", read_state}, {"save_state", write_state}, {NULL, NULL}};
    lua_pushlightuserdata(L, ctx);
    luaL_setfuncs(L, bindings, 1);
}

int64_t desktop_deadline(void)
{
    unsigned mask = overlay_subscriptions();
    int64_t next = INT64_MAX;
    if (mask & SEV_BIT(SEV_WINDOWS_CHANGED)) next = desktop.changed ? 0 : desktop.next_windows;
    if ((mask & SEV_BIT(SEV_MINUTE)) && desktop.next_minute < next) next = desktop.next_minute;
    if ((mask & SEV_BIT(SEV_MEDIA_CHANGED)) && desktop.next_media < next) next = desktop.next_media;
    if ((mask & SEV_BIT(SEV_AUDIO_PEAK)) && desktop.next_peak < next) next = desktop.next_peak;
    return next;
}

void desktop_update(void)
{
    unsigned mask = overlay_subscriptions();
    int64_t now = app_now();
    if (mask & SEV_BIT(SEV_WINDOWS_CHANGED)) {
        refresh_windows(now);
        if (desktop.changed) {
            desktop.changed = false;
            overlay_broadcast(SEV_WINDOWS_CHANGED, NULL, NULL);
        }
    }
    if ((mask & SEV_BIT(SEV_MINUTE)) && now >= desktop.next_minute) {
        SYSTEMTIME t;
        GetLocalTime(&t);
        bool changed = desktop.local.wYear && memcmp(&t, &desktop.local, offsetof(SYSTEMTIME, wSecond));
        desktop.local = t;
        desktop.next_minute = now + g_app.qpc_freq;
        if (changed) overlay_broadcast(SEV_MINUTE, NULL, NULL);
    }
    unsigned flags = 0;
    if (mask & SEV_BIT(SEV_MEDIA_CHANGED)) flags |= MEDIA_PLAYBACK;
    if (mask & SEV_BIT(SEV_AUDIO_PEAK)) flags |= MEDIA_PEAK;
    if (flags) {
        request_media(flags, now);
        MediaSample s = media_snapshot();
        MediaSample old = desktop.media;
        desktop.media = s;
        if ((flags & MEDIA_PLAYBACK) && old.state != s.state) overlay_broadcast(SEV_MEDIA_CHANGED, NULL, NULL);
        if ((flags & MEDIA_PEAK) && old.peak_serial != s.peak_serial) overlay_broadcast(SEV_AUDIO_PEAK, NULL, NULL);
    }
}

void desktop_shutdown(void)
{
    media_shutdown();
    memset(&desktop, 0, sizeof(desktop));
}
