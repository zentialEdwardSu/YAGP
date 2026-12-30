#include "cli.h"
#include "overlay.h"
#include "presets.h"
#include "log.h"
#include <stdio.h>

void cli_context_menu(Overlay *o, int x, int y)
{
    int id = o->id;
    HMENU menu = CreatePopupMenu();
    if (!menu) return;
    overlay_build_menu(o, menu, 0);
    UINT cmd = app_track_menu(menu, x, y);
    DestroyMenu(menu);
    if (cmd >= OVERLAY_LEADER_CMD_BASE)
        overlay_leader_command(cmd);
    else if (cmd && (o = overlay_find(id)) != NULL)
        overlay_command(o, cmd); /* May free o. */
}

/* Colour of the main media's first top-left pixel, ignoring any current key.
 * Uses the in-memory source directly for still images and unkeyed full-size
 * frame-0 GIFs, avoiding redundant disk I/O and decoding. */
static bool corner_color(const Overlay *o, uint32_t *rgb)
{
    const GifStream *main_gif = o->clips[0].gif;
    if (main_gif && main_gif->is_still && main_gif->still.src_rgba) {
        const uint8_t *px = main_gif->still.src_rgba; /* Straight RGBA of pixel (0, 0). */
        if (px[3] == 0) return false;
        *rgb = ((uint32_t)px[0] << 16) | ((uint32_t)px[1] << 8) | px[2];
        return true;
    }
    if (main_gif && !main_gif->is_still && !o->key_enabled && !o->clips[0].parked && o->play.clip == 0 &&
        o->play.frame == 0 && main_gif->out_w == main_gif->width && main_gif->out_h == main_gif->height &&
        main_gif->bgra) {
        const uint8_t *px = main_gif->bgra; /* Premultiplied BGRA (alpha 0 or 255). */
        if (px[3] == 0) return false;
        *rgb = ((uint32_t)px[2] << 16) | ((uint32_t)px[1] << 8) | px[0];
        return true;
    }
    GifStream g;
    if (gif_stream_open(&g, o->path) != 0) return false;
    bool ok = gif_stream_next(&g) == 1;
    const uint8_t *px = g.bgra; /* Full-size canvas: B, G, R, A of pixel (0, 0). */
    bool opaque = ok && px && px[3] != 0;
    if (opaque) *rgb = (uint32_t)px[2] << 16 | (uint32_t)px[1] << 8 | px[0];
    gif_stream_close(&g);
    return opaque;
}

typedef struct ScalePreview {
    int id; /* Not a pointer: the overlay can be removed while the dialog is open. */
    POINT anchor; /* Fixed centre: re-deriving it each step would drift by rounding. */
} ScalePreview;

static void preview_scale(int pct, void *ctx)
{
    ScalePreview *sp = (ScalePreview *)ctx;
    Overlay *o = overlay_find(sp->id);
    if (o) overlay_preview_scale(o, pct, sp->anchor);
}

void overlay_command(Overlay *o, UINT cmd)
{
    if (cmd >= OVERLAY_CMD_PREVIEW && cmd < OVERLAY_CMD_SPAN) {
        UINT index = cmd - OVERLAY_CMD_PREVIEW;
        if (index < (UINT)o->clip_count) overlay_preview(o, o->clips[index].name);
        return;
    }
    switch (cmd) {
    case OVERLAY_CMD_HITBOX:
        overlay_toggle_debug_box(o);
        return;
    case OVERLAY_CMD_PAUSE:
        overlay_set_paused(o, !o->paused);
        return;
    case OVERLAY_CMD_REPLACE:
        app_pick_files(PICK_REPLACE, o);
        break;
    case OVERLAY_CMD_TOPMOST:
        overlay_set_topmost(o, !overlay_effective_topmost(o));
        break;
    case OVERLAY_CMD_LOCK:
        overlay_set_locked(o, !overlay_effective_drag_locked(o));
        break;
    case OVERLAY_CMD_CLICKTHROUGH:
        overlay_clickthrough(o, !overlay_effective_clickthrough(o));
        if (o->clickthrough) {
            log_info("GIF #%d: click-through enabled", o->id);
            app_notify(TXT_CLICKTHROUGH_ON_TITLE, TXT_CLICKTHROUGH_ON_TEXT);
        }
        break;
    case OVERLAY_CMD_HIDE:
        overlay_set_hidden(o, !o->hidden);
        if (o->hidden) app_notify(TXT_HIDDEN_TITLE, TXT_HIDDEN_TEXT);
        break;
    case OVERLAY_CMD_LEADER_NONE:
        overlay_unbind_leader(o);
        break;
    case OVERLAY_CMD_RECENTER:
        overlay_recenter(o);
        break;
    case OVERLAY_CMD_REMOVE:
        app_remove_overlay(o);
        return;
    case OVERLAY_CMD_COLOR_KEY: {
        uint32_t rgb = o->key_rgb;
        int tol = o->key_tolerance;
        int id = o->id;
        if (!o->key_enabled && !corner_color(o, &rgb)) rgb = 0x00FF00;
        bool ok = app_prompt_color_key(&rgb, &tol);
        o = overlay_find(id); /* Removed while the dialog was open? (nested message loop) */
        if (!ok || !o) return;
        o->key_enabled = true;
        o->key_rgb = rgb;
        o->key_tolerance = tol;
        overlay_apply_color_key(o);
        break;
    }
    case OVERLAY_CMD_COLOR_KEY_CORNER: {
        uint32_t rgb;
        if (!corner_color(o, &rgb)) {
            app_notify(TXT_NO_KEY_TITLE, TXT_NO_KEY_TEXT);
            return;
        }
        o->key_enabled = true;
        o->key_rgb = rgb;
        overlay_apply_color_key(o);
        break;
    }
    case OVERLAY_CMD_SCALE: {
        /* While the dialog is open:
         * - the script is suspended, so it cannot move the window away from the
         *   anchor the preview re-centres on at every step;
         * - the canvas is full size, so the preview shrinks the real image like
         *   the final result instead of stretching a small canvas (which makes
         *   nearest-neighbour columns double up and shimmer as the slider moves).
         * The scaled canvas is rebuilt once when the dialog closes. */
        ScalePreview sp = {o->id, overlay_begin_scale(o)};
        int pct = o->scale_pct;
        bool ok = app_prompt_scale(&pct, preview_scale, &sp);
        /* The dialog runs a nested message loop in which the overlay's own menu
         * and the tray menu stay usable: it may have been removed meanwhile. */
        o = overlay_find(sp.id);
        if (!o) return;
        if (ok) preview_scale(pct, &sp); /* On cancel the preview is already reverted. */
        overlay_finish_scale(o);
        if (!ok) return;
        break;
    }
    case OVERLAY_CMD_SCRIPT_NONE:
        overlay_set_script(o, NULL);
        break;
    case OVERLAY_CMD_SCRIPT_PATROL:
    case OVERLAY_CMD_SCRIPT_WANDER:
    case OVERLAY_CMD_SCRIPT_BOUNCE:
    case OVERLAY_CMD_SCRIPT_FOLLOW:
    case OVERLAY_CMD_SCRIPT_FLEE:
    case OVERLAY_CMD_SCRIPT_LOOK:
        overlay_set_script(o, OVERLAY_BUILTINS[cmd - OVERLAY_CMD_SCRIPT_PATROL].spec);
        break;
    case OVERLAY_CMD_SCRIPT_FILE:
        app_pick_files(PICK_SCRIPT, o);
        return;
    case OVERLAY_CMD_SCRIPT_NEW_PATROL:
    case OVERLAY_CMD_SCRIPT_NEW_WANDER:
    case OVERLAY_CMD_SCRIPT_NEW_BOUNCE:
    case OVERLAY_CMD_SCRIPT_NEW_FOLLOW:
    case OVERLAY_CMD_SCRIPT_NEW_FLEE:
    case OVERLAY_CMD_SCRIPT_NEW_LOOK: {
        const Builtin *b = &OVERLAY_BUILTINS[cmd - OVERLAY_CMD_SCRIPT_NEW_PATROL];
        wchar_t name[64];
        _snwprintf_s(name, 64, _TRUNCATE, L"my_%hs", b->chunk);
        app_new_script(o, b->resource, name);
        return; /* Bound when the helper reports the saved path. */
    }
    case OVERLAY_CMD_SCRIPT_RELOAD:
        overlay_set_script(o, o->script_spec);
        break;
    case OVERLAY_CMD_COLOR_KEY_OFF:
        if (!o->key_enabled) return;
        o->key_enabled = false;
        overlay_apply_color_key(o);
        break;
    default:
        return;
    }
    app_changed();
}

#define LEADER_ID_SPAN 100000
void overlay_leader_command(UINT cmd)
{
    if (cmd < OVERLAY_LEADER_CMD_BASE) return;
    UINT packed = cmd - OVERLAY_LEADER_CMD_BASE;
    Overlay *follower = overlay_find((int)(packed / LEADER_ID_SPAN));
    Overlay *leader = overlay_find((int)(packed % LEADER_ID_SPAN));
    if (!follower || !leader) return;
    wchar_t err[256];
    if (!overlay_bind_leader(follower, leader, err, ARRAYSIZE(err))) app_notify(TXT_MENU_LEADER, err);
}

void overlay_build_menu(const Overlay *o, HMENU menu, UINT base)
{
    HMENU leader = CreatePopupMenu();
    if (leader) {
        AppendMenuW(leader, MF_STRING | (o->leader ? 0 : MF_CHECKED), base + OVERLAY_CMD_LEADER_NONE,
                    TXT_MENU_LEADER_NONE);
        if (overlay_has_followers(o)) {
            AppendMenuW(leader, MF_STRING | MF_GRAYED, 0, TXT_MENU_LEADER_CHAIN);
        } else {
            for (Overlay *cand = g_app.overlays; cand; cand = cand->next) {
                if (cand == o || cand->leader) continue;
                wchar_t label[MAX_PATH + 32];
                _snwprintf_s(label, ARRAYSIZE(label), _TRUNCATE, L"%s  #%d", overlay_name(cand), cand->id);
                AppendMenuW(leader, MF_STRING | (o->leader == cand ? MF_CHECKED : 0),
                            OVERLAY_LEADER_CMD_BASE + (UINT)o->id * LEADER_ID_SPAN + (UINT)cand->id, label);
            }
        }
        AppendMenuW(menu, MF_POPUP | (o->leader ? MF_CHECKED : 0), (UINT_PTR)leader, TXT_MENU_LEADER);
    }
    HMENU key = CreatePopupMenu();
    if (key) {
        wchar_t label[64];
        if (o->key_enabled) {
            _snwprintf_s(label, 64, _TRUNCATE, TXT_MENU_KEY_CURRENT, (unsigned)o->key_rgb, o->key_tolerance);
            AppendMenuW(key, MF_STRING | MF_GRAYED, 0, label);
            AppendMenuW(key, MF_SEPARATOR, 0, NULL);
        }
        AppendMenuW(key, MF_STRING, base + OVERLAY_CMD_COLOR_KEY, TXT_MENU_KEY_HEX);
        AppendMenuW(key, MF_STRING, base + OVERLAY_CMD_COLOR_KEY_CORNER, TXT_MENU_KEY_CORNER);
        AppendMenuW(key, MF_STRING | (o->key_enabled ? 0 : MF_GRAYED), base + OVERLAY_CMD_COLOR_KEY_OFF,
                    TXT_MENU_KEY_OFF);
    }
    HMENU motion = CreatePopupMenu();
    if (motion) {
        const wchar_t *spec = o->script_spec ? o->script_spec : L"";
        const Builtin *cur = find_builtin(spec);
        if (o->script_state == SCRIPT_FAILED) {
            AppendMenuW(motion, MF_STRING | MF_GRAYED, 0, TXT_MENU_SCRIPT_FAILED);
            AppendMenuW(motion, MF_SEPARATOR, 0, NULL);
        }
        AppendMenuW(motion, MF_STRING | (*spec ? 0 : MF_CHECKED), base + OVERLAY_CMD_SCRIPT_NONE, TXT_MENU_SCRIPT_NONE);
        for (int i = 0; i < BUILTIN_COUNT; ++i) {
            AppendMenuW(motion, MF_STRING | (cur == &OVERLAY_BUILTINS[i] ? MF_CHECKED : 0),
                        base + OVERLAY_CMD_SCRIPT_PATROL + (UINT)i, OVERLAY_BUILTINS[i].label);
        }
        AppendMenuW(motion, MF_SEPARATOR, 0, NULL);
        if (*spec && !cur) AppendMenuW(motion, MF_STRING | MF_GRAYED | MF_CHECKED, 0, file_part(spec));
        AppendMenuW(motion, MF_STRING, base + OVERLAY_CMD_SCRIPT_FILE, TXT_MENU_SCRIPT_FILE);
        HMENU fresh = CreatePopupMenu(); /* Freed with its parent (DestroyMenu is recursive). */
        if (fresh) {
            for (int i = 0; i < BUILTIN_COUNT; ++i) {
                AppendMenuW(fresh, MF_STRING, base + OVERLAY_CMD_SCRIPT_NEW_PATROL + (UINT)i,
                            OVERLAY_BUILTINS[i].label);
            }
            AppendMenuW(motion, MF_POPUP, (UINT_PTR)fresh, TXT_MENU_SCRIPT_NEW);
        }
        AppendMenuW(motion, MF_STRING | (*spec ? 0 : MF_GRAYED), base + OVERLAY_CMD_SCRIPT_RELOAD,
                    TXT_MENU_SCRIPT_RELOAD);
        AppendMenuW(motion, MF_SEPARATOR, 0, NULL);
        UINT enabled = overlay_effective_hidden(o) ? MF_GRAYED : 0;
        AppendMenuW(motion, MF_STRING | enabled | (o->debug_box ? MF_CHECKED : 0), base + OVERLAY_CMD_HITBOX,
                    TXT_MENU_HITBOX);
        HMENU clips = o->still_image ? NULL : CreatePopupMenu();
        if (clips) {
            for (int i = 0; i < o->clip_count; ++i) {
                wchar_t name[SCRIPT_CLIP_NAME_MAX];
                if (MultiByteToWideChar(CP_UTF8, 0, o->clips[i].name, -1, name, ARRAYSIZE(name)))
                    AppendMenuW(clips, MF_STRING, base + OVERLAY_CMD_PREVIEW + (UINT)i, name);
            }
            AppendMenuW(motion, MF_POPUP | enabled, (UINT_PTR)clips, TXT_MENU_PREVIEW);
        }
    }
    UINT chk;
    AppendMenuW(menu, MF_STRING | (o->failed || o->still_image ? MF_GRAYED : 0), base + OVERLAY_CMD_PAUSE,
                o->paused ? TXT_MENU_RESUME : TXT_MENU_PAUSE);
    AppendMenuW(menu, MF_STRING, base + OVERLAY_CMD_REPLACE, TXT_MENU_REPLACE);
    AppendMenuW(menu, MF_SEPARATOR, 0, NULL);
    {
        wchar_t label[32];
        _snwprintf_s(label, 32, _TRUNCATE, TXT_MENU_SCALE, o->scale_pct);
        AppendMenuW(menu, MF_STRING | (overlay_effective_hidden(o) ? MF_GRAYED : 0), base + OVERLAY_CMD_SCALE, label);
    }
    if (key) AppendMenuW(menu, MF_POPUP | (o->key_enabled ? MF_CHECKED : 0), (UINT_PTR)key, TXT_MENU_COLOR_KEY);
    if (o->leader) {
        if (motion) DestroyMenu(motion);
        AppendMenuW(menu, MF_STRING | MF_GRAYED, 0, TXT_MENU_SCRIPT_FOLLOWER);
    } else if (motion) {
        bool on = o->script_spec && *o->script_spec;
        AppendMenuW(menu, MF_POPUP | (on ? MF_CHECKED : 0), (UINT_PTR)motion, TXT_MENU_SCRIPT);
    }
    chk = overlay_effective_topmost(o) ? MF_CHECKED : 0;
    AppendMenuW(menu, MF_STRING | chk, base + OVERLAY_CMD_TOPMOST, TXT_MENU_TOPMOST);
    chk = overlay_effective_drag_locked(o) ? MF_CHECKED : 0;
    AppendMenuW(menu, MF_STRING | chk, base + OVERLAY_CMD_LOCK, TXT_MENU_LOCK);
    chk = overlay_effective_clickthrough(o) ? MF_CHECKED : 0;
    AppendMenuW(menu, MF_STRING | chk, base + OVERLAY_CMD_CLICKTHROUGH, TXT_MENU_CLICKTHROUGH);
    AppendMenuW(menu, MF_STRING, base + OVERLAY_CMD_RECENTER, TXT_MENU_RECENTER);
    AppendMenuW(menu, MF_SEPARATOR, 0, NULL);
    AppendMenuW(menu, MF_STRING, base + OVERLAY_CMD_HIDE, o->hidden ? TXT_MENU_SHOW : TXT_MENU_HIDE);
    AppendMenuW(menu, MF_STRING, base + OVERLAY_CMD_REMOVE, TXT_MENU_REMOVE);
}
