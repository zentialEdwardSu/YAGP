/* Keep the CLI file paths and lazy file mappings for saved tray configurations. */
#include "compose.h"
#include "group.h"
#include "i18n.h"
#include "log.h"

#include <windows.h>
#include <stdlib.h>
#include <string.h>

bool group_import_compose(const wchar_t *compose_path, wchar_t *err, size_t cap)
{
    if (err && cap) err[0] = 0;
    const wchar_t *file_base = wcsrchr(compose_path, L'\\');
    file_base = file_base ? file_base + 1 : compose_path;
    const wchar_t *ext = wcsrchr(file_base, L'.');
    if (!ext || _wcsicmp(ext, L".compose") != 0) {
        if (err) _snwprintf_s(err, cap, _TRUNCATE, TXT_GROUP_ERR_COMPOSE);
        return false;
    }

    ComposeDoc doc;
    if (!compose_parse_file(compose_path, &doc, err, cap)) return false;

    GroupEntry *entries = calloc((size_t)doc.count, sizeof(*entries));
    if (!entries) {
        if (err) _snwprintf_s(err, cap, _TRUNCATE, TXT_GROUP_ERR_CREATE);
        compose_free(&doc);
        return false;
    }
    for (int i = 0; i < doc.count; ++i) {
        ComposeMember *m = &doc.members[i];
        entries[i].leader_index = m->leader_index;
        entries[i].has_position = m->has_position;
        OverlayConfig *cfg = &entries[i].cfg;
        cfg->path = m->media;
        cfg->package = compose_path;
        cfg->script = m->script;
        cfg->x = m->x;
        cfg->y = m->y;
        cfg->scale_pct = m->scale_pct;
        cfg->paused = m->paused;
        cfg->topmost = m->topmost;
        cfg->locked = m->locked;
        cfg->clickthrough = m->clickthrough;
        cfg->hidden = m->hidden;
        cfg->key_enabled = m->key_enabled;
        cfg->key_rgb = m->key_rgb;
        cfg->key_tolerance = m->key_tolerance;
    }
    bool ok = group_load(doc.name, doc.root, entries, doc.count, err, cap);
    free(entries);
    compose_free(&doc);
    return ok;
}

bool group_create_template(const wchar_t *path, wchar_t *err, size_t cap)
{
    if (err && cap) err[0] = 0;
    const wchar_t *fname = wcsrchr(path, L'\\');
    fname = fname ? fname + 1 : path;
    const wchar_t *ext = wcsrchr(fname, L'.');
    if (!ext || _wcsicmp(ext, L".compose") != 0) {
        if (err) _snwprintf_s(err, cap, _TRUNCATE, TXT_GROUP_ERR_COMPOSE);
        return false;
    }

    static const char TEMPLATE[] = TXT_U8_COMPOSE_TEMPLATE;

    HANDLE h = CreateFileW(path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE) {
        log_warn("cannot create compose template (error %lu)", (unsigned long)GetLastError());
        if (err) _snwprintf_s(err, cap, _TRUNCATE, TXT_GROUP_ERR_WRITE);
        return false;
    }
    DWORD len = (DWORD)strlen(TEMPLATE);
    DWORD written = 0;
    BOOL ok = WriteFile(h, TEMPLATE, len, &written, NULL);
    CloseHandle(h);
    if (!ok || written != len) {
        DeleteFileW(path);
        log_warn("cannot write compose template (error %lu)", (unsigned long)GetLastError());
        if (err) _snwprintf_s(err, cap, _TRUNCATE, TXT_GROUP_ERR_WRITE);
        return false;
    }
    return true;
}
