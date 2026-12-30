#include "yagp.h"
#include "app.h"
#include "applog.h"
#include "cursor_hook.h"
#include "desktop.h"
#include "dispatcher.h"
#include "group.h"
#include "monitors.h"
#include "log.h"
#include "overlay.h"

#include <objbase.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define EVENT_CLASS L"libyagp.Engine"
typedef struct State {
    struct State *next;
    char *key, *value;
} State;

struct Yagp {
    App runtime;
    YagpOptions host;
    YagpStorageResolver resolve_storage;
    DWORD owner;
    Dispatcher *queue;
    State *states;
    int64_t retry;
    int cascade;
    bool updating, stopped, com, overlay_class, event_class;
    bool cursor, input, display;
};

/* The Win32 hook and overlay class are shared resources. Reject a second
 * active engine instead of silently aliasing two unrelated host contexts. */
static volatile LONG reserved;
static Yagp *active;
App *yagp_runtime;

static void host_log(log_Event *event)
{
    if (!active || !active->host.log || !yagp_check_access(active) || g_app.shutting_down) return;
    char line[2048];
    _vsnprintf_s(line, sizeof(line), _TRUNCATE, event->fmt, event->ap);
    active->host.log(active->host.user, log_level_string(event->level), line);
}

int64_t app_now(void)
{
    LARGE_INTEGER t;
    QueryPerformanceCounter(&t);
    return t.QuadPart;
}

unsigned yagp_abi_version(void)
{
    return YAGP_ABI_VERSION;
}

uint64_t app_storage_id(const wchar_t *package, const wchar_t *image)
{
    if (!active->resolve_storage) return app_uid_alloc();
    return active->resolve_storage(active->host.user, package, image);
}

uint64_t app_uid_alloc(void)
{
    /* Keep automatic storage IDs distinct across engine recreation. */
    static uint64_t high_water;
    if (g_app.next_uid <= high_water) g_app.next_uid = high_water + 1;
    high_water = g_app.next_uid;
    return g_app.next_uid++;
}

int64_t app_deadline(void)
{
    if (!g_app.device) return active->retry;
    if (render_device_lost(g_app.device) || overlay_peers_dirty()) return 0;
    int64_t earliest = desktop_deadline();
    for (Overlay *o = g_app.overlays; o; o = o->next) {
        int64_t t = overlay_deadline(o);
        if (t < earliest) earliest = t;
    }
    return earliest;
}

static void recover_device(void)
{
    for (Overlay *o = g_app.overlays; o; o = o->next)
        overlay_detach_surface(o);
    render_device_destroy(g_app.device);
    g_app.device = render_device_create();
    if (!g_app.device) {
        log_error("device recreation failed; retrying in 2 s");
        active->retry = app_now() + 2 * g_app.qpc_freq;
        return;
    }
    active->retry = 0;
    log_info("D3D11 device recreated");
    for (Overlay *o = g_app.overlays; o; o = o->next) {
        if (overlay_attach_surface(o)) o->next_frame = app_now();
    }
    overlay_refresh_hook();
}

static void app_tick(void)
{
    if (!g_app.device && app_now() < active->retry) return;
    if (!g_app.device || render_device_lost(g_app.device)) {
        log_warn("device lost; recreating");
        recover_device();
        return;
    }
    int64_t now = app_now();
    int64_t slack = g_app.qpc_freq / 1000;
    bool moved = false;
    for (Overlay *o = g_app.overlays; o; o = o->next) {
        if (overlay_service(o, now, slack)) moved = true;
        if (o->dragging) moved = true;
    }
    /* Only when something moved, so an idle tray still does no work. */
    if (moved || overlay_peers_dirty()) overlay_update_contacts();
    if (render_device_lost(g_app.device)) recover_device();
}

void app_link_overlay(Overlay *o)
{
    Overlay **tail = &g_app.overlays;
    while (*tail)
        tail = &(*tail)->next;
    *tail = o;
}

void app_remove_overlay(Overlay *o)
{
    if (g_app.ui) g_app.ui->removing(o);
    Group *group = o->group;
    if (overlay_has_followers(o)) overlay_leader_removed(o);
    for (Overlay **p = &g_app.overlays; *p; p = &(*p)->next) {
        if (*p == o) {
            *p = o->next;
            o->next = NULL;
            if (!o->hidden && !(group && group->hidden)) overlay_announce(o, false);
            char u8[MAX_PATH * 4];
            log_info("removed GIF #%d: %s", o->id, applog_u8(overlay_name(o), u8, sizeof(u8)));
            overlay_destroy(o);
            break;
        }
    }
    group_after_member_removed(group);
    overlay_refresh_hook();
    app_changed();
}

static void destroy_all_overlays(void)
{
    while (g_app.overlays) {
        Overlay *o = g_app.overlays;
        g_app.overlays = o->next;
        overlay_destroy(o);
    }
}

void app_changed(void)
{
    if (!g_app.shutting_down && g_app.ui) g_app.ui->changed();
}

void app_modal_begin(void)
{
    if (g_app.ui) g_app.ui->modal_begin();
}

void app_modal_end(void)
{
    if (g_app.ui) g_app.ui->modal_end();
}

bool app_notify(const wchar_t *title, const wchar_t *text)
{
    if (g_app.ui) return g_app.ui->notify(title, text);
    if (!active->host.notify || g_app.shutting_down) return false;
    active->host.notify(active->host.user, title, text);
    return true;
}

void app_error(const wchar_t *fmt, const wchar_t *arg)
{
    if (g_app.ui)
        g_app.ui->error(fmt, arg);
    else {
        wchar_t text[1024];
        _snwprintf_s(text, ARRAYSIZE(text), _TRUNCATE, fmt, arg);
        app_notify(L"YAGP", text);
    }
}

static LRESULT CALLBACK event_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    switch (msg) {
    case WM_CLOSE:
        return 0;
    case WM_APP_CURSOR:
        active->cursor = true;
        break;
    case WM_APP_HOOK_INPUT:
        active->input = true;
        break;
    case WM_SETTINGCHANGE:
        if (wp != SPI_SETWORKAREA) return DefWindowProcW(hwnd, msg, wp, lp);
        active->display = true;
        break;
    case WM_DISPLAYCHANGE:
    case WM_DPICHANGED:
        active->display = true;
        break;
    default:
        return DefWindowProcW(hwnd, msg, wp, lp);
    }
    if (!g_app.shutting_down) SetEvent(g_app.wakeup);
    return 0;
}

int yagp_check_access(const Yagp *e)
{
    return e && e->owner == GetCurrentThreadId();
}

static YagpResult access_status(Yagp *e)
{
    if (!e) return YAGP_INVALID;
    if (!yagp_check_access(e)) return YAGP_WRONG_THREAD;
    if (e->stopped || e->runtime.shutting_down) return YAGP_CLOSED;
    if (e->runtime.borrowed) return YAGP_BUSY;
    return YAGP_OK;
}

YagpResult yagp_post(Yagp *e, YagpTask task)
{
    return e ? dispatcher_submit(e->queue, task, NULL) : YAGP_INVALID;
}

YagpResult yagp_invoke_async(Yagp *e, YagpTask task, YagpCompletion done)
{
    return e && done ? dispatcher_submit(e->queue, task, done) : YAGP_INVALID;
}

YagpResult yagp_request_stop(Yagp *e)
{
    if (!e) return YAGP_INVALID;
    dispatcher_close(e->queue);
    return YAGP_OK;
}

void *yagp_wake_handle(Yagp *e)
{
    return e ? e->runtime.wakeup : NULL;
}

unsigned yagp_next_timeout(Yagp *e)
{
    if (access_status(e) != YAGP_OK) return UINT32_MAX;
    if (WaitForSingleObject(g_app.wakeup, 0) == WAIT_OBJECT_0) return 0;
    int64_t t = app_deadline();
    if (t == INT64_MAX) return UINT32_MAX;
    int64_t left = t - app_now();
    if (left <= 0) return 0;
    double ms = (double)left * 1000.0 / (double)g_app.qpc_freq;
    if (ms >= UINT32_MAX - 1.0) return UINT32_MAX - 1;
    return (unsigned)ms + (ms > (unsigned)ms ? 1u : 0u);
}

YagpResult yagp_create(const YagpOptions *opts, Yagp **out)
{
    if (!out) return YAGP_INVALID;
    *out = NULL;
    if (opts && (opts->queue_limit > 1048576u || (opts->cache_dir && wcslen(opts->cache_dir) >= MAX_PATH)))
        return YAGP_INVALID;
    if (InterlockedCompareExchange(&reserved, 1, 0)) return YAGP_BUSY;
    Yagp *e = calloc(1, sizeof(*e));
    if (!e) {
        InterlockedExchange(&reserved, 0);
        return YAGP_FAILED;
    }
    active = e;
    yagp_runtime = &e->runtime;
    if (opts) e->host = *opts;
    e->owner = GetCurrentThreadId();
    log_set_quiet(true);
    static bool registered;
    if (e->host.log && !registered) registered = log_add_callback(host_log, NULL, LOG_TRACE) == 0;
    e->com = SUCCEEDED(CoInitializeEx(NULL, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE));
    LARGE_INTEGER freq;
    QueryPerformanceFrequency(&freq);
    g_app.qpc_freq = freq.QuadPart;
    g_app.next_overlay_id = 1;
    FILETIME now;
    GetSystemTimePreciseAsFileTime(&now);
    g_app.next_uid = ((uint64_t)now.dwHighDateTime << 32) | now.dwLowDateTime;
    if (e->host.cache_dir) wcsncpy_s(g_app.cache_dir, MAX_PATH, e->host.cache_dir, _TRUNCATE);
    e->host.cache_dir = NULL;
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                            (LPCWSTR)&reserved, &g_app.instance))
        goto fail;
    g_app.wakeup = CreateEventW(NULL, TRUE, FALSE, NULL);
    if (!g_app.wakeup) goto fail;
    e->queue = dispatcher_create(g_app.wakeup, e->host.queue_limit);
    if (!e->queue) goto fail;
    WNDCLASSW wc = {0};
    wc.hInstance = g_app.instance;
    wc.lpfnWndProc = event_proc;
    wc.lpszClassName = EVENT_CLASS;
    if (!RegisterClassW(&wc)) goto fail;
    e->event_class = true;
    g_app.events = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, EVENT_CLASS, L"", WS_POPUP, 0, 0, 0, 0, NULL,
                                   NULL, g_app.instance, NULL);
    if (!g_app.events || !overlay_register_class(g_app.instance)) goto fail;
    e->overlay_class = true;
    monitors_refresh();
    g_app.device = render_device_create();
    if (!g_app.device) goto fail;
    *out = e;
    return YAGP_OK;
fail:
    yagp_destroy(e);
    return YAGP_FAILED;
}

YagpResult yagp_stop(Yagp *e)
{
    if (!e) return YAGP_INVALID;
    if (!yagp_check_access(e)) return YAGP_WRONG_THREAD;
    if (e->stopped) return YAGP_OK;
    if (e->updating || e->runtime.borrowed || e->runtime.shutting_down) return YAGP_BUSY;
    g_app.shutting_down = true;
    if (e->queue) {
        dispatcher_close(e->queue);
        dispatcher_drain(e->queue, e);
    }
    ULONGLONG started = GetTickCount64();
    cursor_hook_shutdown();
    desktop_shutdown();
    destroy_all_overlays();
    while (g_app.groups)
        group_destroy(g_app.groups);
    clip_shutdown();
    ULONGLONG elapsed = GetTickCount64() - started;
    if (elapsed >= 250) log_warn("closing overlays and workers took %llu ms", (unsigned long long)elapsed);
    render_device_destroy(g_app.device);
    g_app.device = NULL;
    if (g_app.events) DestroyWindow(g_app.events);
    if (e->event_class) UnregisterClassW(EVENT_CLASS, g_app.instance);
    if (e->overlay_class) overlay_shutdown(g_app.instance);
    if (g_app.wakeup) ResetEvent(g_app.wakeup);
    while (e->states) {
        State *s = e->states;
        e->states = s->next;
        free(s->key);
        free(s->value);
        free(s);
    }
    if (e->com) CoUninitialize();
    e->stopped = true;
    active = NULL;
    yagp_runtime = NULL;
    InterlockedExchange(&reserved, 0);
    return YAGP_OK;
}

YagpResult yagp_destroy(Yagp *e)
{
    YagpResult r = yagp_stop(e);
    if (r != YAGP_OK) return r;
    dispatcher_destroy(e->queue);
    if (e->runtime.wakeup) CloseHandle(e->runtime.wakeup);
    free(e);
    return YAGP_OK;
}

YagpResult yagp_update(Yagp *e)
{
    YagpResult r = access_status(e);
    if (r != YAGP_OK) return r;
    if (e->updating) return YAGP_BUSY;
    e->updating = true;
    ResetEvent(g_app.wakeup);
    dispatcher_drain(e->queue, e);
    if (!dispatcher_closing(e->queue)) {
        ++g_app.borrowed;
        void *job;
        while ((job = clip_take_finished()) != NULL)
            overlay_cache_ready(job);
        if (e->display) {
            e->display = false;
            monitors_refresh();
            for (Overlay *o = g_app.overlays; o; o = o->next)
                overlay_screens_changed(o);
        }
        if (e->cursor) {
            e->cursor = false;
            overlay_cursor_moved();
        }
        if (e->input) {
            e->input = false;
            overlay_hook_input();
        }
        desktop_update();
        app_tick();
        --g_app.borrowed;
    }
    e->updating = false;
    if (dispatcher_closing(e->queue)) {
        yagp_stop(e);
        return YAGP_CLOSED;
    }
    return YAGP_OK;
}

const char *app_host_state(const char *name)
{
    for (State *s = active->states; s; s = s->next)
        if (!strcmp(s->key, name)) return s->value;
    return NULL;
}

const char *app_read_state(void *ctx, const char *key)
{
    YagpOptions *h = &active->host;
    uint64_t uid = ((Overlay *)ctx)->uid;
    return uid && h->read ? h->read(h->user, uid, key) : NULL;
}

bool app_write_state(void *ctx, const char *key, const char *value)
{
    YagpOptions *h = &active->host;
    uint64_t uid = ((Overlay *)ctx)->uid;
    return uid && h->write && h->write(h->user, uid, key, value);
}

YagpResult yagp_set_state(Yagp *e, const char *name, const char *value)
{
    YagpResult r = access_status(e);
    if (r != YAGP_OK) return r;
    if (!name || !*name || strlen(name) > 256) return YAGP_INVALID;
    State **link = &e->states;
    while (*link && strcmp((*link)->key, name))
        link = &(*link)->next;
    State *s = *link;
    if (!value) {
        if (s) {
            *link = s->next;
            free(s->key);
            free(s->value);
            free(s);
        }
        return YAGP_OK;
    }
    char *copy = _strdup(value);
    if (!copy) return YAGP_FAILED;
    if (!s) {
        s = calloc(1, sizeof(*s));
        if (!s || !(s->key = _strdup(name))) {
            free(copy);
            free(s);
            return YAGP_FAILED;
        }
        *link = s;
    }
    free(s->value);
    s->value = copy;
    return YAGP_OK;
}

YagpResult yagp_emit(Yagp *e, const char *name, const char *data)
{
    YagpResult r = access_status(e);
    if (r != YAGP_OK) return r;
    if (!name || !*name) return YAGP_INVALID;
    ++g_app.borrowed;
    overlay_broadcast(SEV_HOST, name, data);
    --g_app.borrowed;
    return YAGP_OK;
}

YagpResult yagp_set_storage_resolver(Yagp *e, YagpStorageResolver resolver)
{
    YagpResult r = access_status(e);
    if (r == YAGP_OK) e->resolve_storage = resolver;
    return r;
}

bool app_add_character(const OverlayConfig *cfg, uint64_t *id)
{
    if (!g_app.device) return false;
    ++g_app.borrowed;
    Overlay *o = overlay_create(cfg, false, active->cascade++);
    if (!o) {
        --g_app.borrowed;
        return false;
    }
    app_link_overlay(o);
    overlay_start_script(o);
    if (id) *id = (uint64_t)o->id;
    overlay_announce(o, true);
    overlay_refresh_hook();
    app_changed();
    --g_app.borrowed;
    return true; /* A script error is recoverable, see script_failed. */
}

static const wchar_t *image_name(const YagpAsset *image)
{
    return image->name && *image->name ? image->name : L"main";
}

static void character_config(OverlayConfig *cfg, const YagpCharacterData *character)
{
    cfg->data = character;
    cfg->path = image_name(&character->image);
    cfg->script = character->script.name;
    cfg->scale_pct = 100;
    cfg->topmost = true;
    cfg->key_tolerance = 16;
}

YagpResult yagp_load(Yagp *e, const YagpCharacterData *character, uint64_t *id)
{
    YagpResult r = access_status(e);
    if (r != YAGP_OK) return r;
    if (!valid_character(character)) return YAGP_INVALID;
    if (!g_app.device) return YAGP_BUSY;
    OverlayConfig cfg = {0};
    character_config(&cfg, character);
    return app_add_character(&cfg, id) ? YAGP_OK : YAGP_FAILED;
}

YagpResult yagp_load_compose(Yagp *e, const YagpComposeData *compose)
{
    YagpResult r = access_status(e);
    if (r != YAGP_OK) return r;
    if (!compose || !compose->members || !compose->count || compose->count > GROUP_MEMBER_LIMIT) return YAGP_INVALID;
    if (!g_app.device) return YAGP_BUSY;
    const wchar_t *name = compose->name && *compose->name ? compose->name : L"group";
    GroupEntry entries[GROUP_MEMBER_LIMIT] = {0};
    for (size_t i = 0; i < compose->count; ++i) {
        const YagpMember *m = &compose->members[i];
        if (!valid_character(&m->character) ||
            (m->scale_pct && (m->scale_pct < APP_SCALE_MIN || m->scale_pct > APP_SCALE_MAX)) ||
            (m->key_enabled && (m->key_rgb > 0xffffff || m->key_tolerance < 0 || m->key_tolerance > 255)) ||
            (m->leader && (m->leader > compose->count || compose->members[m->leader - 1].leader)))
            return YAGP_INVALID;
        entries[i].leader_index = (int)m->leader - 1;
        entries[i].has_position = m->has_position != 0;
        OverlayConfig *cfg = &entries[i].cfg;
        character_config(cfg, &m->character);
        cfg->package = name;
        cfg->x = m->x;
        cfg->y = m->y;
        if (m->scale_pct) cfg->scale_pct = m->scale_pct;
        cfg->paused = m->paused != 0;
        cfg->hidden = m->hidden != 0;
        cfg->topmost = m->topmost != 0;
        cfg->locked = m->locked != 0;
        cfg->clickthrough = m->clickthrough != 0;
        cfg->key_enabled = m->key_enabled != 0;
        cfg->key_rgb = m->key_rgb;
        cfg->key_tolerance = m->key_tolerance;
    }
    wchar_t err[512] = {0};
    ++g_app.borrowed;
    bool ok = group_load(name, NULL, entries, (int)compose->count, err, ARRAYSIZE(err));
    if (!ok) app_notify(L"YAGP", err);
    --g_app.borrowed;
    return ok ? YAGP_OK : YAGP_FAILED;
}

YagpResult yagp_load_file(Yagp *e, const wchar_t *image, const wchar_t *script, uint64_t *id)
{
    YagpResult r = access_status(e);
    if (r != YAGP_OK) return r;
    YagpCharacterData data = {0};
    r = yagp_read_file(image, &data.image);
    if (r == YAGP_OK && script && *script) {
        if (!wcsncmp(script, L"builtin:", 8))
            data.script.name = script;
        else
            r = asset_read_script(script, &data.script);
    }
    if (r == YAGP_OK) r = yagp_load(e, &data, id);
    yagp_free_asset(&data.script);
    yagp_free_asset(&data.image);
    return r;
}

YagpResult yagp_load_compose_file(Yagp *e, const wchar_t *path)
{
    YagpResult r = access_status(e);
    if (r != YAGP_OK) return r;
    YagpComposeData data = {0};
    wchar_t err[512] = {0};
    r = yagp_parse_compose(path, &data, err, ARRAYSIZE(err));
    if (r == YAGP_OK) {
        r = yagp_load_compose(e, &data);
        yagp_free_compose(&data);
    } else if (*err) {
        ++g_app.borrowed;
        app_notify(L"YAGP", err);
        --g_app.borrowed;
    }
    return r;
}

YagpResult yagp_list(Yagp *e, YagpCharacter *items, size_t capacity, size_t *count)
{
    YagpResult r = access_status(e);
    if (r != YAGP_OK) return r;
    if (!count || (!items && capacity)) return YAGP_INVALID;
    size_t n = 0;
    for (Overlay *o = g_app.overlays; o; o = o->next) {
        if (n < capacity) overlay_describe(o, &items[n]);
        ++n;
    }
    *count = n;
    return items && n > capacity ? YAGP_FULL : YAGP_OK;
}

/* Hold this borrow across synchronous Win32 and Lua calls. No host code
 * can invalidate the resolved character until finish_character returns. */
static YagpResult borrow_character(Yagp *e, uint64_t id, Overlay **o)
{
    YagpResult r = access_status(e);
    if (r != YAGP_OK) return r;
    *o = overlay_find(id);
    if (!*o) return YAGP_NOT_FOUND;
    ++g_app.borrowed;
    return YAGP_OK;
}

static YagpResult finish_character(YagpResult result)
{
    --g_app.borrowed;
    return result;
}

YagpResult yagp_remove(Yagp *e, uint64_t id)
{
    Overlay *o;
    YagpResult r = borrow_character(e, id, &o);
    if (r != YAGP_OK) return r;
    app_remove_overlay(o);
    return finish_character(YAGP_OK);
}

YagpResult yagp_set_visible(Yagp *e, uint64_t id, int visible)
{
    Overlay *o;
    YagpResult r = borrow_character(e, id, &o);
    if (r != YAGP_OK) return r;
    if (visible && o->group && o->group->hidden) group_set_hidden(o->group, false);
    overlay_set_hidden(o, !visible);
    app_changed();
    return finish_character(YAGP_OK);
}

YagpResult yagp_set_paused(Yagp *e, uint64_t id, int paused)
{
    Overlay *o;
    YagpResult r = borrow_character(e, id, &o);
    if (r != YAGP_OK) return r;
    if (o->still_image && paused) return finish_character(YAGP_INVALID);
    overlay_set_paused(o, paused != 0);
    return finish_character(YAGP_OK);
}

YagpResult yagp_set_clickthrough(Yagp *e, uint64_t id, int enabled)
{
    Overlay *o;
    YagpResult r = borrow_character(e, id, &o);
    if (r != YAGP_OK) return r;
    overlay_clickthrough(o, enabled != 0);
    app_changed();
    return finish_character(YAGP_OK);
}

YagpResult yagp_set_script(Yagp *e, uint64_t id, const YagpAsset *script)
{
    Overlay *o;
    YagpResult r = borrow_character(e, id, &o);
    if (r != YAGP_OK) return r;
    if (!valid_script(script)) return finish_character(YAGP_INVALID);
    bool ok = overlay_set_script_data(o, script);
    app_changed();
    return finish_character(ok ? YAGP_OK : YAGP_FAILED);
}

YagpResult yagp_reload(Yagp *e, uint64_t id)
{
    Overlay *o;
    YagpResult r = borrow_character(e, id, &o);
    if (r != YAGP_OK) return r;
    overlay_set_script(o, o->script_spec);
    return finish_character(o->script_state == SCRIPT_FAILED ? YAGP_FAILED : YAGP_OK);
}

YagpResult yagp_preview(Yagp *e, uint64_t id, const char *clip)
{
    Overlay *o;
    YagpResult r = borrow_character(e, id, &o);
    if (r != YAGP_OK) return r;
    if (!clip || !*clip) return finish_character(YAGP_INVALID);
    bool ok = overlay_preview(o, clip);
    return finish_character(ok ? YAGP_OK : YAGP_FAILED);
}

YagpResult yagp_replace(Yagp *e, uint64_t id, const YagpAsset *image)
{
    Overlay *o;
    YagpResult r = borrow_character(e, id, &o);
    if (r != YAGP_OK) return r;
    if (!valid_image(image)) return finish_character(YAGP_INVALID);
    bool ok = overlay_replace(o, image_name(image), image);
    if (ok) app_changed();
    return finish_character(ok ? YAGP_OK : YAGP_FAILED);
}
