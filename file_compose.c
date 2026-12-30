/* File adapter. The parsed result is independent of any engine or window. */
#include <windows.h>
#include <stdlib.h>
#include <wchar.h>
#include "yagp.h"
#include "compose.h"
#include "assets.h"

void yagp_free_compose(YagpComposeData *compose)
{
    if (!compose) return;
    YagpMember *members = (YagpMember *)compose->members;
    for (size_t i = 0; i < compose->count; ++i) {
        yagp_free_asset(&members[i].character.image);
        yagp_free_asset(&members[i].character.script);
    }
    free(members);
    free((void *)compose->name);
    memset(compose, 0, sizeof(*compose));
}

YagpResult yagp_parse_compose(const wchar_t *path, YagpComposeData *out, wchar_t *error, size_t capacity)
{
    if (error && capacity) error[0] = 0;
    if (!out) return YAGP_INVALID;
    memset(out, 0, sizeof(*out));
    if (!path || !*path || (!error && capacity)) return YAGP_INVALID;
    ComposeDoc doc;
    if (!compose_parse_file(path, &doc, error, capacity)) return YAGP_FAILED;
    YagpMember *members = calloc((size_t)doc.count, sizeof(*members));
    out->members = members;
    out->name = _wcsdup(doc.name && *doc.name ? doc.name : L"group");
    YagpResult r = members && out->name ? YAGP_OK : YAGP_FAILED;
    for (int i = 0; i < doc.count && r == YAGP_OK; ++i) {
        ComposeMember *m = &doc.members[i];
        YagpMember *dest = &members[i];
        ++out->count;
        r = yagp_read_file(m->media, &dest->character.image);
        if (r == YAGP_OK && m->script) r = asset_read_script(m->script, &dest->character.script);
        if (r != YAGP_OK || !valid_character(&dest->character)) {
            if (error && capacity) _snwprintf_s(error, capacity, _TRUNCATE, L"cannot read member %d", i + 1);
            if (r == YAGP_OK) r = YAGP_INVALID;
            break;
        }
        dest->leader = (unsigned)(m->leader_index + 1);
        dest->has_position = m->has_position;
        dest->x = m->x;
        dest->y = m->y;
        dest->scale_pct = m->scale_pct;
        dest->paused = m->paused;
        dest->hidden = m->hidden;
        dest->topmost = m->topmost;
        dest->locked = m->locked;
        dest->clickthrough = m->clickthrough;
        dest->key_enabled = m->key_enabled;
        dest->key_rgb = m->key_rgb;
        dest->key_tolerance = m->key_tolerance;
    }
    compose_free(&doc);
    if (r != YAGP_OK) yagp_free_compose(out);
    return r;
}
