#include "group.h"

#include <windows.h>
#include <wchar.h>

#include <stdlib.h>
#include <string.h>

#include "app.h"
#include "applog.h"
#include "config.h"
#include "i18n.h"
#include "log.h"
#include "overlay.h"

#define GROUP_PATH_MAX (MAX_PATH * 4)

static wchar_t *dup_wcs(const wchar_t *s)
{
    if (!s) return NULL;
    size_t n = (wcslen(s) + 1) * sizeof(wchar_t);
    wchar_t *d = (wchar_t *)malloc(n);
    if (d) memcpy(d, s, n);
    return d;
}

/* Replaces TSV control delimiters in group display names with spaces so saved
 * config records remain structurally valid. */
static void sanitize_name(wchar_t *s)
{
    for (; *s; ++s) {
        if (*s == L'\t' || *s == L'\r' || *s == L'\n') *s = L' ';
    }
}

static void normalize_folder(wchar_t *s)
{
    size_t n = wcslen(s);
    while (n > 3 && (s[n - 1] == L'\\' || s[n - 1] == L'/'))
        s[--n] = 0;
}

static void make_absolute_folder(wchar_t *s, size_t cap)
{
    wchar_t full[GROUP_PATH_MAX];
    DWORD n = GetFullPathNameW(s, ARRAYSIZE(full), full, NULL);
    if (n > 0 && n < ARRAYSIZE(full)) wcsncpy_s(s, cap, full, _TRUNCATE);
    normalize_folder(s);
}

/* Allocates and appends a Group to g_app.groups with a canonical folder path. */
Group *group_create(const wchar_t *name, const wchar_t *folder)
{
    Group *g = (Group *)calloc(1, sizeof(*g));
    if (!g) return NULL;
    wchar_t norm[GROUP_PATH_MAX];
    wcsncpy_s(norm, ARRAYSIZE(norm), folder ? folder : L"", _TRUNCATE);
    if (folder) make_absolute_folder(norm, ARRAYSIZE(norm));
    g->uid = app_uid_alloc();
    g->name = dup_wcs(name && *name ? name : L"group");
    g->folder = dup_wcs(norm);
    if (!g->name || !g->folder) {
        free(g->name);
        free(g->folder);
        free(g);
        return NULL;
    }
    sanitize_name(g->name);
    Group **tail = &g_app.groups;
    while (*tail)
        tail = &(*tail)->next;
    *tail = g;
    return g;
}

void group_destroy(Group *g)
{
    if (!g) return;
    for (Overlay *o = g_app.overlays; o; o = o->next) {
        if (o->group == g) o->group = NULL;
    }
    for (Group **p = &g_app.groups; *p; p = &(*p)->next) {
        if (*p == g) {
            *p = g->next;
            break;
        }
    }
    free(g->name);
    free(g->folder);
    free(g);
}

Group *group_find_uid(uint64_t uid)
{
    if (!uid) return NULL;
    for (Group *g = g_app.groups; g; g = g->next) {
        if (g->uid == uid) return g;
    }
    return NULL;
}

Group *group_find_folder(const wchar_t *folder)
{
    if (!folder) return NULL;
    wchar_t norm[GROUP_PATH_MAX];
    wcsncpy_s(norm, ARRAYSIZE(norm), folder, _TRUNCATE);
    make_absolute_folder(norm, ARRAYSIZE(norm));
    for (Group *g = g_app.groups; g; g = g->next) {
        if (_wcsicmp(g->folder, norm) == 0) return g;
    }
    return NULL;
}

int group_member_count(const Group *g)
{
    int n = 0;
    if (!g) return 0;
    for (const Overlay *o = g_app.overlays; o; o = o->next) {
        if (o->group == g) ++n;
    }
    return n;
}

bool group_is_empty(const Group *g)
{
    return group_member_count(g) == 0;
}

void group_set_hidden(Group *g, bool hidden)
{
    if (!g || g->hidden == hidden) return;
    g->hidden = hidden;
    for (Overlay *o = g_app.overlays; o; o = o->next) {
        if (o->group == g) overlay_refresh_visibility(o);
    }
    app_changed();
}

void group_after_member_removed(Group *g)
{
    if (!g || g->removing) return;
    if (group_is_empty(g)) {
        group_destroy(g);
        app_changed();
    }
}

void group_remove(Group *g)
{
    if (!g) return;
    g->removing = true;
    Overlay *o = g_app.overlays;
    while (o) {
        Overlay *next = o->next;
        if (o->group == g) app_remove_overlay(o);
        o = next;
    }
    group_destroy(g);
    app_changed();
}

static void unique_group_name(const wchar_t *base, wchar_t *out, size_t cap)
{
    wcsncpy_s(out, cap, base, _TRUNCATE);
    for (int n = 2; n < 1000; ++n) {
        bool used = false;
        for (Group *g = g_app.groups; g; g = g->next) {
            if (_wcsicmp(g->name, out) == 0) {
                used = true;
                break;
            }
        }
        if (!used) return;
        _snwprintf_s(out, cap, _TRUNCATE, L"%s (%d)", base, n);
    }
}

static void leaf_name(const wchar_t *folder, wchar_t *out, size_t cap)
{
    wchar_t tmp[GROUP_PATH_MAX];
    wcsncpy_s(tmp, ARRAYSIZE(tmp), folder, _TRUNCATE);
    normalize_folder(tmp);
    const wchar_t *p = wcsrchr(tmp, L'\\');
    p = p ? p + 1 : tmp;
    if (!*p) p = L"group";
    wcsncpy_s(out, cap, p, _TRUNCATE);
}

/* Tears down every overlay created for g when group_load fails mid-way.
 * Because peer_added is deferred until the entire import succeeds, rollback does
 * not emit orphan peer_added / peer_removed notifications. */
static void rollback_group(Group *g)
{
    Overlay **p = &g_app.overlays;
    while (*p) {
        Overlay *o = *p;
        if (o->group == g) {
            *p = o->next;
            o->leader = NULL;
            overlay_destroy(o);
        } else {
            p = &o->next;
        }
    }
    group_destroy(g);
}

bool group_load(const wchar_t *name, const wchar_t *folder, const GroupEntry *entries, int count, wchar_t *err,
                size_t cap)
{
    if (err && cap) err[0] = 0;
    if (!entries || count < 1 || count > GROUP_MEMBER_LIMIT) return false;
    if (folder && group_find_folder(folder)) {
        if (err) _snwprintf_s(err, cap, _TRUNCATE, TXT_GROUP_ERR_EXISTS);
        return false;
    }
    wchar_t base[128], unique[160];
    if (name && *name)
        wcsncpy_s(base, ARRAYSIZE(base), name, _TRUNCATE);
    else
        leaf_name(folder ? folder : L"group", base, ARRAYSIZE(base));
    unique_group_name(base, unique, ARRAYSIZE(unique));
    Group *g = group_create(unique, folder);
    if (!g) {
        if (err) _snwprintf_s(err, cap, _TRUNCATE, TXT_GROUP_ERR_CREATE);
        return false;
    }

    Overlay *created[GROUP_MEMBER_LIMIT];
    Overlay **tail = &g_app.overlays;
    while (*tail)
        tail = &(*tail)->next;

    bool ok = true;
    for (int i = 0; i < count && ok; ++i) {
        Overlay *o = overlay_create(&entries[i].cfg, entries[i].has_position, i);
        if (!o) {
            if (err) _snwprintf_s(err, cap, _TRUNCATE, TXT_GROUP_ERR_LOAD);
            ok = false;
            break;
        }
        *tail = o;
        tail = &o->next;
        o->group = g;
        created[i] = o;
    }

    for (int i = 0; i < count && ok; ++i) {
        int leader = entries[i].leader_index;
        if (leader < 0) continue;
        if (leader >= count || !overlay_bind_leader(created[i], created[leader], err, cap)) {
            ok = false;
            break;
        }
    }

    if (ok) {
        /* Announce new members only once the group is committed so failed
         * imports never leak phantom peer_added events to other scripts. */
        for (int i = 0; i < count; ++i) {
            if (!created[i]->hidden) overlay_announce(created[i], true);
        }
        for (int i = 0; i < count; ++i)
            overlay_start_script(created[i]);
        char u8[MAX_PATH * 4];
        log_info("loaded group: %s (%d member(s))", applog_u8(g->name, u8, sizeof(u8)), count);
        overlay_refresh_hook();
        app_changed();
    } else {
        rollback_group(g);
    }

    return ok;
}
