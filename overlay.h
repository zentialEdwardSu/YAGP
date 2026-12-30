#ifndef YAGP_OVERLAY_H
#define YAGP_OVERLAY_H

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <stdbool.h>
#include <stdint.h>

#include "clip.h"
#include "config.h"
#include "dx11_renderer.h"
#include "gif_stream.h"
#include "input_fsm.h"
#include "script.h"
#include "transform.h"

#define OVERLAY_MAX_CLIPS 32

/* Playback of the clip on screen. Frame numbers are 0-based. */
typedef struct Playback {
    int clip; /* Index into Overlay.clips. */
    int frame; /* Frame on screen (decoded last). */
    int from, to; /* Range; to = -1: up to the end (count unknown until the cache is ready). */
    int loops_left; /* < 0 = forever. */
    double speed;
    bool held; /* Finished: holding the last frame (clip_end delivered). */
    bool playing; /* yagp.set_playing */
    GifSnapshot range_start; /* Canvas at `from`, for jumping back in a sub-range loop. */
    bool has_snapshot;
} Playback;

typedef enum ScriptState { SCRIPT_NONE, SCRIPT_PENDING, SCRIPT_LOADING, SCRIPT_RUNNING, SCRIPT_FAILED } ScriptState;

typedef struct Overlay {
    struct Overlay *next;
    HWND hwnd;
    HWND debug_box; /* Optional owned, click-through outline. */
    RenderSurface *surface;
    int64_t surface_retry; /* Nonzero while a visible surface is awaiting recreation. */
    wchar_t *path; /* The main GIF (clips[0]); relative clip paths start from its folder. */
    Clip clips[OVERLAY_MAX_CLIPS];
    int clip_count; /* clips[0] is always "main". */
    Playback play;
    int scale_pct;
    bool paused, topmost, locked, clickthrough;
    /* Window hidden and swap chain released: no animation, no script ticks, not
     * seen by other scripts. Shown again from the tray menu. */
    bool hidden;
    struct Group *group; /* NULL = not in a group. */
    uint64_t uid; /* Stable config identity. */
    struct Overlay *leader; /* NULL = not a follower. */
    bool still_image; /* PNG/JPG/JPEG: animation controls are unavailable. */
    bool key_enabled; /* Colour key applied while compositing. */
    uint32_t key_rgb; /* 0xRRGGBB */
    int key_tolerance; /* Per-channel, 0-255. */
    bool failed; /* Decoder error; keeps showing the last good frame. */
    bool is_static; /* Single frame, single pass: nothing to schedule. */
    int64_t next_frame; /* QPC tick at which the next frame is due. */
    /* Motion script (see script.h). script_spec is "" / "builtin:<name>" / a .lua path
     * and survives failures, so "reload" and the saved config keep it. */
    Script *script;
    wchar_t *script_spec;
    Asset *script_asset;
    Asset **clip_assets;
    size_t asset_count;
    ScriptState script_state;
    unsigned subs; /* script_subscriptions(script), cached. */
    bool dragging; /* Inside a user move loop: the script is suspended. */
    bool scaling; /* Scale dialog open: the script is suspended too. */
    bool flip_x;
    double pos_x, pos_y; /* Layout box top-left (untransformed), sub-pixel. */
    int win_x, win_y; /* Window's actual top-left, tracked from WM_WINDOWPOSCHANGED. */
    double vx, vy; /* px/s over the last script tick, seen by other scripts. */
    int64_t next_tick, last_tick, tick_interval;
    int64_t next_timer; /* QPC tick of the script's earliest timer; INT64_MAX = none. */
    int id; /* yagp.id; unique for this run. */
    int hitbox_override[4];
    bool has_override;
    char *name_u8; /* overlay_name() as UTF-8, for other scripts' peer tables. */
    /* Script transform (window pixels of the layout box). The window is the
     * bounding box of the transform (union of both ends while animating), at
     * aabb[] relative to the layout box. */
    XformAnim xf;
    bool xf_animating;
    int aabb[4]; /* l t r b relative to pos_x/pos_y. */
    double opacity;
    int64_t xf_end; /* QPC tick at which the animation ends (transform_end). */
    double op_from, op_to, op_t0, op_dur; /* Opacity animation (seconds, app clock). */
    int op_easing;
    /* Input. */
    InputFsm input;
    bool draggable; /* yagp.set_draggable base; script overrides it. */
    int cursor_shape; /* ScriptCursor */
    int ct_override; /* yagp.set_clickthrough: -1 none, else 0/1; overrides clickthrough, not saved. */
    int locked_override; /* yagp.set_locked: -1 none, else 0/1; not saved. */
    int topmost_override; /* yagp.set_topmost: -1 none, else 0/1; not saved. */
    int draggable_override; /* yagp.set_draggable: -1 none, else 0/1; not saved. */
    bool tracking; /* TrackMouseEvent armed. */
    bool sys_drag; /* The current move loop was started by our default left drag. */
    int64_t hover_at; /* Click-through hover check (QPC); INT64_MAX = none. */
    int64_t next_poll; /* Polling fallback when the mouse hook is unavailable; INT64_MAX = off. */
    POINT poll_cursor;
    int poll_buttons; /* Bits 1 << button held at the last poll. */
    bool peer_dirty; /* Moved / resized since the last peer_moved round. */
} Overlay;

bool overlay_effective_locked(const Overlay *o);
bool overlay_effective_topmost(const Overlay *o);
bool overlay_effective_clickthrough(const Overlay *o);
bool overlay_effective_draggable(const Overlay *o);
bool overlay_effective_drag_locked(const Overlay *o);

void overlay_cache_ready(void *job);

void overlay_shutdown(HINSTANCE instance);
bool overlay_register_class(HINSTANCE instance);
/* use_position=false places the window centred on the primary work area. */
Overlay *overlay_create(const OverlayConfig *cfg, bool use_position, int cascade);
/* Start a pending script once the character and any leaders have been linked. */
void overlay_start_script(Overlay *o);
void overlay_destroy(Overlay *o);

bool overlay_is_animating(const Overlay *o);
/* Has a live motion script that should be ticked (update or a timer). */
bool overlay_is_moving(const Overlay *o);
/* Earliest QPC tick the overlay needs the UI thread (frame, tick, timer,
 * transform end); INT64_MAX = none. */
int64_t overlay_deadline(const Overlay *o);
/* Runs whatever is due at now: frame, update(dt), timers, transform_end.
 * Returns true if the overlay may have moved. */
bool overlay_service(Overlay *o, int64_t now, int64_t slack);
/* An overlay moved, appeared or vanished since the last overlay_update_contacts. */
bool overlay_peers_dirty(void);
/* spec: NULL/"" = none, "builtin:patrol|wander|bounce", or an absolute .lua path.
 * Load errors are reported with app_notify; the spec is kept either way. */
void overlay_set_script(Overlay *o, const wchar_t *spec);
bool overlay_set_script_data(Overlay *o, const YagpAsset *script);
/* Display layout changed (monitors.c already refreshed). */
void overlay_screens_changed(Overlay *o);
/* Compares every overlay's rect with the last call and delivers on_collide /
 * on_separate, and peer_moved for overlays that moved. Call once per tick. */
void overlay_update_contacts(void);
/* peer_added / peer_removed to every other script. */
void overlay_announce(Overlay *o, bool added);
/* Hide (keep loaded) or show again. Showing re-centres a GIF whose monitor
 * has gone away meanwhile. */
void overlay_set_hidden(Overlay *o, bool hidden);
void overlay_set_paused(Overlay *o, bool paused);
/* Re-applies the effective visibility (member hidden OR group hidden). */
void overlay_refresh_visibility(Overlay *o);

bool overlay_has_followers(const Overlay *o);
bool overlay_bind_leader(Overlay *follower, Overlay *leader, wchar_t *err, size_t cap);
void overlay_unbind_leader(Overlay *follower);
void overlay_leader_removed(Overlay *leader);

/* Device-loss recovery: drop / rebuild the swap chain on g_app.device. */
void overlay_detach_surface(Overlay *o);
bool overlay_attach_surface(Overlay *o);

/* Global mouse hook plumbing (cursor subscriptions, click-through input). */
void overlay_refresh_hook(void);
void overlay_cursor_moved(void);
void overlay_hook_input(void);

/* Swap in another GIF, keeping position, scale and settings. */
struct YagpCharacter;
void overlay_describe(const Overlay *o, struct YagpCharacter *out);
void overlay_clickthrough(Overlay *o, bool enabled);
bool overlay_preview(Overlay *o, const char *clip);
unsigned overlay_subscriptions(void);
void overlay_broadcast(ScriptEvent ev, const char *name, const char *data);
bool overlay_replace(Overlay *o, const wchar_t *path, const YagpAsset *image);
void overlay_to_config(const Overlay *o, OverlayConfig *out);
Overlay *overlay_find(uint64_t id);
bool overlay_effective_hidden(const Overlay *o);
void overlay_toggle_debug_box(Overlay *o);
void overlay_apply_color_key(Overlay *o);
POINT overlay_begin_scale(Overlay *o);
void overlay_preview_scale(Overlay *o, int pct, POINT anchor);
void overlay_finish_scale(Overlay *o);
void overlay_recenter(Overlay *o);
void overlay_set_topmost(Overlay *o, bool enabled);
void overlay_set_locked(Overlay *o, bool enabled);
const wchar_t *overlay_name(const Overlay *o);

#endif
