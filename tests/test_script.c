/* Lua sandbox, host API, event/filter, timer, follower, logging, and preset
 * regression tests for script.c. Runs against a fake window and monitor layout. */
#include "contacts.h"
#include "i18n.h"
#include "log.h"
#include "monitors.h"
#include "script.h"
#include "test_framework.h"

/* ---- fake host window and world ------------------------------------------- */

typedef struct FakeWin {
    double x, y;
    int w, h;
    bool flip;
    int flips, rate;
    ScriptMouse mouse;
    bool mouse_ok;
    int id;
    const char *name;
    bool scripted;
    int box[4];
    int gw, gh;
    bool ovr;
    int ovr_box[4];
    bool still;
    bool hidden;
    bool paused;
} FakeWin;

static void fake_hitbox(const FakeWin *f, int out[4])
{
    hitbox_in_window(f->ovr ? f->ovr_box : f->box, f->gw ? f->gw : f->w, f->gh ? f->gh : f->h, f->w, f->h, f->flip,
                     out);
}

static FakeWin *s_world[8];
static int s_world_n;

static void world_set(FakeWin **wins, int n)
{
    for (int i = 0; i < n; ++i)
        s_world[i] = wins[i];
    s_world_n = n;
}

static void get_rect(void *ctx, double *x, double *y, int *w, int *h)
{
    FakeWin *f = (FakeWin *)ctx;
    *x = f->x;
    *y = f->y;
    *w = f->w;
    *h = f->h;
}
static void set_pos(void *ctx, double x, double y)
{
    FakeWin *f = (FakeWin *)ctx;
    f->x = x;
    f->y = y;
}
static void set_flip(void *ctx, bool v)
{
    FakeWin *f = (FakeWin *)ctx;
    if (f->flip != v) f->flips++;
    f->flip = v;
}
static void set_rate(void *ctx, int hz)
{
    ((FakeWin *)ctx)->rate = hz;
}
static bool get_mouse(void *ctx, ScriptMouse *m)
{
    FakeWin *f = (FakeWin *)ctx;
    if (!f->mouse_ok) return false;
    *m = f->mouse;
    return true;
}
static int get_peers(void *ctx, ScriptPeer *out, int cap)
{
    int n = 0;
    for (int i = 0; i < s_world_n && n < cap; ++i) {
        const FakeWin *f = s_world[i];
        if (f == (const FakeWin *)ctx) continue;
        ScriptPeer *p = &out[n++];
        memset(p, 0, sizeof(*p));
        p->id = f->id;
        p->x = f->x;
        p->y = f->y;
        p->w = f->w;
        p->h = f->h;
        p->scripted = f->scripted;
        p->name = f->name ? f->name : "peer.gif";
        int hb[4];
        fake_hitbox(f, hb);
        p->hx = f->x + hb[0];
        p->hy = f->y + hb[1];
        p->hw = hb[2];
        p->hh = hb[3];
    }
    return n;
}
static void get_hitbox(void *ctx, int *dx, int *dy, int *w, int *h)
{
    int hb[4];
    fake_hitbox((const FakeWin *)ctx, hb);
    *dx = hb[0];
    *dy = hb[1];
    *w = hb[2];
    *h = hb[3];
}
static void set_hitbox(void *ctx, const int *box)
{
    FakeWin *f = (FakeWin *)ctx;
    f->ovr = box != NULL;
    if (box) {
        f->ovr_box[0] = box[0];
        f->ovr_box[1] = box[1];
        f->ovr_box[2] = box[0] + box[2];
        f->ovr_box[3] = box[1] + box[3];
    }
}
static const ScriptHostOps OPS = {get_rect, set_pos, set_flip, set_rate, get_mouse, get_peers, get_hitbox, set_hitbox};

static void set_mouse(FakeWin *w, int x, int y)
{
    w->mouse.x = x;
    w->mouse.y = y;
    w->mouse_ok = true;
}

static void move_mouse(Script *s, FakeWin *w, int x, int y)
{
    wchar_t err[512];
    set_mouse(w, x, y);
    if (s && !script_cursor(s, x, y, true, err, 512)) printf("  cursor event: %ls\n", err);
}

static double center_dist(const FakeWin *w)
{
    double dx = w->x + w->w / 2.0 - w->mouse.x, dy = w->y + w->h / 2.0 - w->mouse.y;
    return sqrt(dx * dx + dy * dy);
}

/* ---- captured log lines --------------------------------------------------- */

#define LOG_CAP 512
static struct {
    int level;
    char source[160];
    char text[1200];
} s_logs[LOG_CAP];
static int s_logs_n;

static void collect_log(log_Event *ev)
{
    if (s_logs_n >= LOG_CAP) return;
    s_logs[s_logs_n].level = ev->level;
    strncpy_s(s_logs[s_logs_n].source, sizeof(s_logs[0].source), ev->file ? ev->file : "", _TRUNCATE);
    vsnprintf(s_logs[s_logs_n].text, sizeof(s_logs[0].text), ev->fmt, ev->ap);
    ++s_logs_n;
}

static void logs_reset(void)
{
    s_logs_n = 0;
}

static int logs_count(int level)
{
    int n = 0;
    for (int i = 0; i < s_logs_n; ++i) {
        if (level < 0 || s_logs[i].level == level) ++n;
    }
    return n;
}

static bool logs_contain(int level, const char *needle)
{
    for (int i = 0; i < s_logs_n; ++i) {
        if ((level < 0 || s_logs[i].level == level) && strstr(s_logs[i].text, needle)) return true;
    }
    return false;
}

static bool logs_source_contains(const char *needle)
{
    for (int i = 0; i < s_logs_n; ++i) {
        if (strstr(s_logs[i].source, needle)) return true;
    }
    return false;
}

/* ---- helpers -------------------------------------------------------------- */

static bool has_timeout_text(const wchar_t *err)
{
    char prefix[256];
    strncpy_s(prefix, sizeof(prefix), TXT_U8_SCRIPT_TIMEOUT, _TRUNCATE);
    char *pct = strchr(prefix, '%');
    if (pct) *pct = 0;
    wchar_t wide[256];
    if (MultiByteToWideChar(CP_UTF8, 0, prefix, -1, wide, 256) <= 0) return false;
    return wide[0] && wcsstr(err, wide) != NULL;
}

static Script *load_src(FakeWin *w, const char *src, wchar_t *err)
{
    return script_create(&OPS, w, src, strlen(src), "test.lua", "test.gif", w->id, err, 512);
}

static char *read_preset_file(const char *name, size_t *len)
{
    char path[512];
    snprintf(path, sizeof(path), "%s/%s", YAGP_SCRIPT_DIR, name);
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (n < 0 || n > 16 * 1024 * 1024) {
        fclose(f);
        return NULL;
    }
    size_t sz = (size_t)n;
    char *buf = (char *)calloc(sz + 1, 1);
    if (buf && fread(buf, 1, sz, f) != sz) {
        free(buf);
        buf = NULL;
    }
    fclose(f);
    *len = sz;
    return buf;
}

static Script *load_preset(FakeWin *w, const char *name, const char *find, const char *replace, wchar_t *err)
{
    size_t len = 0;
    char *src = read_preset_file(name, &len);
    if (!src) {
        swprintf(err, 512, L"cannot read %hs", name);
        return NULL;
    }
    char *text = src;
    if (find) {
        char *at = strstr(src, find);
        if (!at) {
            free(src);
            swprintf(err, 512, L"%hs: no '%hs'", name, find);
            return NULL;
        }
        size_t head = (size_t)(at - src);
        size_t fl = strlen(find), rl = strlen(replace);
        if (head > len || fl > len - head) {
            free(src);
            swprintf(err, 512, L"bad match bounds");
            return NULL;
        }
        size_t tail = len - head - fl;
        size_t total = head + rl + tail;
        if (total > 16 * 1024 * 1024) {
            free(src);
            swprintf(err, 512, L"preset too large");
            return NULL;
        }
        text = (char *)calloc(total + 1, 1);
        if (!text) {
            free(src);
            swprintf(err, 512, L"out of memory");
            return NULL;
        }
        snprintf(text, total + 1, "%.*s%s%.*s", (int)head, src, replace, (int)tail, at + fl);
        len = total;
    }
    Script *s = script_create(&OPS, w, text, len, name, "test.gif", w->id, err, 512);
    if (text != src) free(text);
    free(src);
    return s;
}

static Monitor make_mon(int x, int y, int w, int h, int taskbar, bool primary)
{
    Monitor m;
    SetRect(&m.bounds, x, y, x + w, y + h);
    SetRect(&m.work, x, y, x + w, y + h - taskbar);
    m.dpi = 96;
    m.primary = primary;
    return m;
}

static bool fits(const FakeWin *w)
{
    LONG l = (LONG)(w->x < 0 ? w->x - 0.5 : w->x + 0.5), t = (LONG)(w->y < 0 ? w->y - 0.5 : w->y + 0.5);
    RECT r = {l, t, l + w->w, t + w->h};
    return monitors_rect_fits(&r);
}

static bool inside(const FakeWin *w, const RECT *r)
{
    return w->x >= r->left - 0.5 && w->y >= r->top - 0.5 && w->x + w->w <= r->right + 0.5 &&
           w->y + w->h <= r->bottom + 0.5;
}

/* ---- fake ext ops & follower ops ------------------------------------------ */

typedef struct FakeExt {
    unsigned subs;
    int subs_calls;
    double now;
    char loaded[8][32];
    int loaded_n;
    char playing[32];
    ScriptPlay last_play;
    int seek_to;
    double matrix[6];
    bool matrix_reset;
    double matrix_dur;
    int cursor, draggable, clickthrough, locked, topmost;
    bool hidden, paused;
    bool is_static;
    double opacity;
    char notify_title[128];
    char notify_text[1024];
    int notify_calls;
    bool notify_ok;
} FakeExt;
static FakeExt s_ext;
static FakeWin *s_follower;

static bool x_load_clip(void *ctx, const char *name, const char *rel, char *err, size_t cap)
{
    (void)ctx;
    if (strstr(rel, "missing")) {
        snprintf(err, cap, "no such file: %s", rel);
        return false;
    }
    strncpy_s(s_ext.loaded[s_ext.loaded_n++ % 8], 32, name, _TRUNCATE);
    return true;
}
static void x_unload_clip(void *ctx, const char *name)
{
    (void)ctx;
    (void)name;
}
static const uint32_t s_delays[3] = {100, 200, 300};
static bool x_clip_info(void *ctx, const char *name, ScriptClipInfo *out)
{
    (void)ctx;
    if (strcmp(name, "nope") == 0) return false;
    out->w = 40;
    out->h = 20;
    out->frames = 3;
    out->duration = 0.6;
    out->delays = s_delays;
    return true;
}
static bool x_play(void *ctx, const char *name, const ScriptPlay *p, char *err, size_t cap)
{
    (void)ctx;
    if (strcmp(name, "nope") == 0) {
        snprintf(err, cap, "no clip named '%s'", name);
        return false;
    }
    strncpy_s(s_ext.playing, 32, name, _TRUNCATE);
    s_ext.last_play = *p;
    return true;
}
static bool x_seek(void *ctx, int frame)
{
    (void)ctx;
    s_ext.seek_to = frame;
    return frame < 3;
}
static void x_get_frame(void *ctx, const char **name, int *frame, int *frames)
{
    (void)ctx;
    *name = s_ext.playing[0] ? s_ext.playing : "main";
    *frame = 1;
    *frames = 3;
}
static void x_set_speed(void *ctx, double v)
{
    (void)ctx;
    (void)v;
}
static void x_set_playing(void *ctx, bool v)
{
    (void)ctx;
    (void)v;
}
static bool x_set_matrix(void *ctx, const double *m, double d, int e)
{
    (void)ctx;
    (void)e;
    s_ext.matrix_reset = m == NULL;
    if (m) memcpy(s_ext.matrix, m, sizeof(s_ext.matrix));
    s_ext.matrix_dur = d;
    return true;
}
static void x_set_opacity(void *ctx, double a, double d, int e)
{
    (void)ctx;
    (void)d;
    (void)e;
    s_ext.opacity = a;
}
static void x_set_cursor(void *ctx, int c)
{
    (void)ctx;
    s_ext.cursor = c;
}
static void x_set_draggable(void *ctx, bool v)
{
    (void)ctx;
    s_ext.draggable = v;
}
static void x_set_clickthrough(void *ctx, bool v)
{
    (void)ctx;
    s_ext.clickthrough = v;
}
static void x_set_locked(void *ctx, bool v)
{
    (void)ctx;
    s_ext.locked = v;
}
static void x_set_topmost(void *ctx, bool v)
{
    (void)ctx;
    s_ext.topmost = v;
}
static bool x_is_static(void *ctx)
{
    (void)ctx;
    return s_ext.is_static;
}
static void x_set_hidden(void *ctx, bool v)
{
    (void)ctx;
    s_ext.hidden = v;
}
static void x_set_paused(void *ctx, bool v)
{
    (void)ctx;
    s_ext.paused = v;
}
static void x_subs_changed(void *ctx, unsigned m)
{
    (void)ctx;
    s_ext.subs = m;
    s_ext.subs_calls++;
}
static double x_now(void *ctx)
{
    (void)ctx;
    return s_ext.now;
}
static bool x_notify(void *ctx, const char *title, const char *text)
{
    (void)ctx;
    ++s_ext.notify_calls;
    strncpy_s(s_ext.notify_title, sizeof(s_ext.notify_title), title ? title : "", _TRUNCATE);
    strncpy_s(s_ext.notify_text, sizeof(s_ext.notify_text), text ? text : "", _TRUNCATE);
    return s_ext.notify_ok;
}

static int follower_list(void *ctx, int *ids, int cap)
{
    (void)ctx;
    if (!s_follower || cap < 1) return 0;
    ids[0] = s_follower->id;
    return 1;
}
static void *follower_resolve(void *ctx, int id)
{
    (void)ctx;
    return s_follower && s_follower->id == id ? s_follower : NULL;
}
static const char *follower_name(void *ctx, int id)
{
    (void)ctx;
    return s_follower && s_follower->id == id ? "follower" : NULL;
}
static bool follower_hidden(void *target)
{
    return ((FakeWin *)target)->hidden;
}
static bool follower_paused(void *target)
{
    return ((FakeWin *)target)->paused;
}
static bool follower_static(void *target)
{
    return ((FakeWin *)target)->still;
}

static const ScriptFollowerOps FOLLOWER_OPS = {follower_list,   follower_resolve, follower_name,
                                               follower_hidden, follower_paused,  follower_static};

static const ScriptHostExtOps EXT = {
    x_load_clip,   x_unload_clip,  x_clip_info,   x_play,       x_seek,          x_get_frame,        x_set_speed,
    x_set_playing, x_set_matrix,   x_set_opacity, x_set_cursor, x_set_draggable, x_set_clickthrough, x_set_locked,
    x_set_topmost, x_subs_changed, x_now,         x_notify,     x_is_static,     x_set_hidden,       x_set_paused,
    NULL};

static const ScriptHostExtOps EXT_FOLLOWERS = {
    x_load_clip,        x_unload_clip, x_clip_info,   x_play,         x_seek,       x_get_frame,
    x_set_speed,        x_set_playing, x_set_matrix,  x_set_opacity,  x_set_cursor, x_set_draggable,
    x_set_clickthrough, x_set_locked,  x_set_topmost, x_subs_changed, x_now,        x_notify,
    x_is_static,        x_set_hidden,  x_set_paused,  &FOLLOWER_OPS};

static Script *load_ext(FakeWin *w, const char *src, wchar_t *err)
{
    return script_create_ex(&OPS, &EXT, w, src, strlen(src), "test.lua", "test.gif", w->id, err, 512);
}

static Script *load_ext_follower(FakeWin *w, const char *src, wchar_t *err)
{
    return script_create_ex(&OPS, &EXT_FOLLOWERS, w, src, strlen(src), "test.lua", "test.gif", w->id, err, 512);
}

static ScriptInput input_at(int button, int x, int y)
{
    ScriptInput in;
    memset(&in, 0, sizeof(in));
    in.button = button;
    in.x = x;
    in.y = y;
    in.gx = x - 100;
    in.gy = y - 100;
    in.opaque = true;
    return in;
}

static bool run_check(Script *s, const char *fn)
{
    wchar_t err[512];
    bool ok = script_event(s, fn, err, 512);
    if (!ok) printf("  %s: %ls\n", fn, err);
    return ok;
}

/* ---- tests ---------------------------------------------------------------- */

static void test_sandbox_and_core_api(void)
{
    FakeWin w = {100, 100, 50, 50, false, 0, 0};
    wchar_t err[512];
    Script *s = load_src(&w,
                         "assert(io == nil and os == nil and require == nil and load == nil)\n"
                         "assert(loadfile == nil and dofile == nil and package == nil and debug == nil)\n"
                         "assert(collectgarbage == nil and string.dump == nil)\n"
                         "assert(type(yagp.pos) == 'function' and yagp.name == 'test.gif')\n",
                         err);
    CHECK(s, "sandbox globals: %ls", err);
    script_destroy(s);

    s = script_create(&OPS, &w, "\x1bLua\x54\x00", 6, "bc", "test.gif", 0, err, 512);
    CHECK(!s && wcsstr(err, L"binary"), "bytecode rejected");
    script_destroy(s);

    s = load_src(&w, "function update() while true do end end", err);
    if (s) {
        CHECK(!script_update(s, 0.016, err, 512) && has_timeout_text(err), "infinite loop timed out");
        script_destroy(s);
    }
    s = load_src(&w, "function update() while true do pcall(function() while true do end end) end end", err);
    if (s) {
        CHECK(!script_update(s, 0.016, err, 512), "pcall loop timed out");
        script_destroy(s);
    }

    s = load_src(&w, "local t = {} for i = 1, 1e8 do t[i] = string.rep('x', 64) .. i end", err);
    CHECK(!s && wcsstr(err, L"memory"), "memory cap enforced");
    script_destroy(s);

    s = load_src(&w, "function update()\n  local x = nil\n  return x.y\nend", err);
    if (s) {
        CHECK(!script_update(s, 0.016, err, 512) && wcsstr(err, L"test.lua:3:"), "runtime error line");
        script_destroy(s);
    }
    s = load_src(&w, "function update(", err);
    CHECK(!s && wcsstr(err, L"test.lua:1:"), "syntax error line");

    s = load_src(&w, "yagp.set_pos(0/0, 0)", err);
    CHECK(!s, "NaN coordinate rejected");
    script_destroy(s);

    s = load_src(&w,
                 "local x, y = yagp.pos() assert(x == 100 and y == 100)\n"
                 "local w, h = yagp.size() assert(w == 50 and h == 50)\n"
                 "yagp.move(5, -5) yagp.set_rate(500)\n"
                 "local ms = yagp.monitors() assert(#ms == 2 and ms[1].primary and ms[2].work.w == 1280)\n"
                 "local m, i = yagp.monitor() assert(i == 1 and m.index == 1)\n"
                 "local dx, dy, dw, dh = yagp.desktop() assert(dx == 0 and dw == 3200)\n"
                 "assert(yagp.fits(0, 0) and not yagp.fits(1900, 1050) and not yagp.fits(-10, 0))\n"
                 "local t1 = yagp.time() local t2 = yagp.time() assert(type(t1) == 'number' and t2 >= t1)\n",
                 err);
    CHECK(s, "core api: %ls", err);
    CHECK(w.x == 105 && w.y == 95 && w.rate == SCRIPT_RATE_MAX, "move and clamped rate");
    script_destroy(s);

    w = (FakeWin){100, 100, 50, 50, false, 0, 0};
    set_mouse(&w, 120, 130);
    w.mouse.left = true;
    s = load_src(&w,
                 "local x, y, ok = yagp.cursor() assert(x == 120 and y == 130 and ok)\n"
                 "local m = yagp.mouse() assert(m.over and m.left and not m.right and m.valid and m.monitor == 1)\n"
                 "local cx, cy = yagp.center() assert(cx == 125 and cy == 125)\n"
                 "local mm, i = yagp.monitor_at(2500, 600) assert(i == 2 and mm.index == 2)\n"
                 "function update() local x, y, ok = yagp.cursor()\n"
                 "  assert(not ok and x == 120 and y == 130 and yagp.mouse().over) end",
                 err);
    CHECK(s, "mouse api: %ls", err);
    if (s) {
        w.mouse_ok = false;
        CHECK(script_update(s, 0.016, err, 512), "unreadable cursor keeps last coords");
        script_destroy(s);
    }
}

static void run_ticks(Script *s, int ticks, FakeWin *w, bool (*ok)(const FakeWin *, const void *), const void *ctx,
                      const char *what)
{
    wchar_t err[512];
    for (int i = 0; i < ticks; ++i) {
        if (!script_update(s, 1.0 / 60, err, 512)) {
            CHECK(false, "%s update failed at %d: %ls", what, i, err);
            return;
        }
        if (!ok(w, ctx)) {
            CHECK(false, "%s out of bounds at %d: (%g, %g)", what, i, w->x, w->y);
            return;
        }
    }
}

static bool ok_in_rect(const FakeWin *w, const void *ctx)
{
    return inside(w, (const RECT *)ctx);
}
static bool ok_fits(const FakeWin *w, const void *ctx)
{
    (void)ctx;
    return fits(w);
}

static void test_presets(void)
{
    wchar_t err[512];
    const Monitor *primary = monitors_get(0);
    const RECT work = primary->work;

    /* bounce default & ROAM & off-screen clamp */
    FakeWin w = {800, 500, 120, 90, false, 0, 0};
    Script *s = load_preset(&w, "bounce.lua", NULL, NULL, err);
    CHECK(s, "bounce: %ls", err);
    if (s) {
        run_ticks(s, 50000, &w, ok_in_rect, &work, "bounce");
        CHECK(w.flips > 0, "bounce flipped");
        script_destroy(s);
    }

    w = (FakeWin){800, 500, 120, 90, false, 0, 0};
    s = load_preset(&w, "bounce.lua", "ROAM = false", "ROAM = true", err);
    CHECK(s, "bounce roam: %ls", err);
    if (s) {
        bool reached = false;
        for (int i = 0; i < 150000; ++i) {
            if (!script_update(s, 1.0 / 60, err, 512)) {
                CHECK(false, "roam: %ls", err);
                break;
            }
            if (!fits(&w)) {
                CHECK(false, "roam left work area at %d", i);
                break;
            }
            if (w.x >= 1920) reached = true;
        }
        CHECK(reached, "roam reached second monitor");
        script_destroy(s);
    }

    w = (FakeWin){-500, 3000, 120, 90, false, 0, 0};
    s = load_preset(&w, "bounce.lua", NULL, NULL, err);
    if (s) {
        CHECK(fits(&w), "bounce clamped off-screen start");
        script_destroy(s);
    }

    /* patrol on primary, second monitor, and clamped below taskbar */
    w = (FakeWin){900, 400, 100, 100, false, 0, 0};
    s = load_preset(&w, "patrol.lua", NULL, NULL, err);
    if (s) {
        double lo = 1e9, hi = -1e9;
        for (int i = 0; i < 20000; ++i) {
            if (!script_update(s, 1.0 / 60, err, 512)) {
                CHECK(false, "patrol: %ls", err);
                break;
            }
            if (w.x < lo) lo = w.x;
            if (w.x > hi) hi = w.x;
        }
        CHECK(lo < 0.5 && hi > 1820 - 0.5 && w.flips >= 2 && w.y == 400, "patrol primary span");
        script_destroy(s);
    }

    w = (FakeWin){900, 1050, 100, 100, false, 0, 0};
    s = load_preset(&w, "patrol.lua", NULL, NULL, err);
    if (s) {
        CHECK(w.y == 1040 - 100, "patrol clamped above taskbar");
        script_destroy(s);
    }

    /* wander & on_screens_changed unplug */
    w = (FakeWin){300, 300, 80, 80, false, 0, 0};
    s = load_preset(&w, "wander.lua", NULL, NULL, err);
    if (s) {
        run_ticks(s, 40000, &w, ok_in_rect, &work, "wander");
        CHECK(w.x != 300 || w.y != 300, "wander moved");
        script_destroy(s);
    }

    w = (FakeWin){2500, 300, 80, 80, false, 0, 0};
    s = load_preset(&w, "wander.lua", NULL, NULL, err);
    if (s) {
        Monitor one[1] = {*primary};
        Monitor saved[2] = {*monitors_get(0), *monitors_get(1)};
        monitors_set_fake(one, 1);
        CHECK(script_event(s, "on_screens_changed", err, 512) && inside(&w, &work), "pulled back on unplug");
        monitors_set_fake(saved, 2);
        script_destroy(s);
    }

    /* follow */
    w = (FakeWin){100, 100, 80, 80, false, 0, 0};
    set_mouse(&w, 1500, 800);
    s = load_preset(&w, "follow.lua", NULL, NULL, err);
    if (s) {
        run_ticks(s, 600, &w, ok_fits, NULL, "follow");
        CHECK(center_dist(&w) <= 61 && !script_has_update(s), "follow arrived and went idle");
        move_mouse(s, &w, 2600, 700);
        run_ticks(s, 1200, &w, ok_fits, NULL, "follow cross");
        CHECK(w.x >= 1920, "follow crossed to monitor 2");
        move_mouse(s, &w, 2500, 50);
        run_ticks(s, 1200, &w, ok_fits, NULL, "follow gap");
        script_destroy(s);
    }

    /* flee */
    w = (FakeWin){900, 500, 80, 80, false, 0, 0};
    set_mouse(&w, 2000, 2000);
    s = load_preset(&w, "flee.lua", NULL, NULL, err);
    if (s) {
        move_mouse(s, &w, 950, 540);
        run_ticks(s, 120, &w, ok_in_rect, &work, "flee");
        CHECK(center_dist(&w) > 150, "flee escaped cursor");
        int cornered = 0, longest = 0, escapes = 0;
        for (int i = 0; i < 600; ++i) {
            move_mouse(s, &w, (int)(w.x + w.w / 2.0) + 30, (int)(w.y + w.h / 2.0) + 30);
            double px = w.x;
            if (!script_update(s, 1.0 / 60, err, 512) || !inside(&w, &work)) {
                CHECK(false, "flee chase");
                break;
            }
            if (w.x - px > 500) ++escapes;
            cornered = (w.x < 1 && w.y < 1) ? cornered + 1 : 0;
            if (cornered > longest) longest = cornered;
        }
        CHECK(escapes > 0 && longest <= 30, "flee escaped corner");
        move_mouse(s, &w, 1900, 1030);
        run_ticks(s, 3600, &w, ok_in_rect, &work, "flee return");
        CHECK(fabs(w.x - 900) < 1 && fabs(w.y - 500) < 1 && !script_has_update(s), "flee returned home and idled");
        move_mouse(s, &w, 950, 540);
        CHECK(script_has_update(s), "flee woke on cursor_near");
        script_destroy(s);
    }
}

static bool overlapping(const FakeWin *a, const FakeWin *b)
{
    int al = (int)lround(a->x), at = (int)lround(a->y), bl = (int)lround(b->x), bt = (int)lround(b->y);
    return contacts_overlap(al, at, al + a->w, at + a->h, bl, bt, bl + b->w, bt + b->h);
}

static FakeWin sprite(double x, double y, int id)
{
    FakeWin f;
    memset(&f, 0, sizeof(f));
    f.x = x;
    f.y = y;
    f.w = f.h = 200;
    f.id = id;
    f.scripted = true;
    f.box[0] = f.box[1] = 80;
    f.box[2] = f.box[3] = 120;
    return f;
}

static RECT hit_rect(const FakeWin *f)
{
    int hb[4];
    fake_hitbox(f, hb);
    LONG l = (LONG)lround(f->x) + hb[0], t = (LONG)lround(f->y) + hb[1];
    RECT r = {l, t, l + hb[2], t + hb[3]};
    return r;
}

static void test_peers_collisions_and_hitbox(void)
{
    wchar_t err[512];
    FakeWin me = sprite(100, 100, 1);
    FakeWin other = {240, 240, 100, 100, false, 0, 0};
    other.id = 2;
    other.name = "plain.gif";
    FakeWin *world[2] = {&me, &other};
    world_set(world, 2);
    set_mouse(&me, 110, 110);

    Script *s = load_src(&me,
                         "local dx, dy, w, h = yagp.hitbox() assert(dx == 80 and dy == 80 and w == 40 and h == 40)\n"
                         "assert(yagp.fits(-80, -80) and not yagp.fits(-81, 0) and not yagp.fits(-80, -80, 200, 200))\n"
                         "assert(#yagp.overlaps() == 0 and #yagp.overlaps(140, 140) == 1)\n"
                         "assert(not yagp.mouse().over)\n"
                         "yagp.set_hitbox(0, 0, 200, 200) assert(yagp.mouse().over)\n"
                         "yagp.set_hitbox(nil) assert(select(3, yagp.hitbox()) == 40)\n",
                         err);
    CHECK(s, "hitbox api: %ls", err);
    script_destroy(s);

    s = load_src(&me, "yagp.set_hitbox(-1, 0, 10, 10)", err);
    CHECK(!s, "negative hitbox rejected");
    script_destroy(s);

    /* Two bouncing sprites with transparent borders: windows overlap, visible hitboxes never do. */
    FakeWin a = sprite(150, 150, 1), b = sprite(900, 500, 2);
    FakeWin *w2[2] = {&a, &b};
    world_set(w2, 2);
    Script *sa = load_preset(&a, "bounce.lua", NULL, NULL, err);
    Script *sb = load_preset(&b, "bounce.lua", NULL, NULL, err);
    int win_ov = 0, hit_ov = 0;
    for (int i = 0; sa && sb && i < 50000; ++i) {
        if (!script_update(sa, 1.0 / 60, err, 512) || !script_update(sb, 1.0 / 60, err, 512)) {
            CHECK(false, "collision bounce: %ls", err);
            break;
        }
        RECT ra = hit_rect(&a), rb = hit_rect(&b);
        if (contacts_overlap(ra.left, ra.top, ra.right, ra.bottom, rb.left, rb.top, rb.right, rb.bottom)) ++hit_ov;
        if (overlapping(&a, &b)) ++win_ov;
    }
    CHECK(hit_ov == 0 && win_ov > 0, "hitboxes stay apart while transparent margins overlap");
    script_destroy(sa);
    script_destroy(sb);
    world_set(NULL, 0);
}

static void test_robustness_and_limits(void)
{
    wchar_t err[512];
    FakeWin w = {100, 100, 50, 50, false, 0, 0};
    ScriptPeer p = {.id = 2, .w = 1, .h = 1, .hw = 1, .hh = 1, .name = "peer.gif"};

    /* Strict _G metatable must not abort when looking up missing callbacks. */
    Script *s = load_src(&w, "setmetatable(_G, {__index = function(_, k) error('undef ' .. k, 2) end})\n", err);
    CHECK(s, "strict load: %ls", err);
    if (s) {
        CHECK(!script_has_update(s) && script_update(s, 0.016, err, 512) && script_event(s, "on_moved", err, 512) &&
                  script_event_peer(s, "on_collide", &p, err, 512),
              "strict missing globals safe");
        script_destroy(s);
    }

    /* Dynamic update define/undefine updates cached script_has_update. */
    s = load_src(&w,
                 "function on_moved() update = function() end end\n"
                 "function on_screens_changed() update = nil end\n",
                 err);
    if (s) {
        CHECK(!script_has_update(s), "has_update initially false");
        CHECK(script_event(s, "on_moved", err, 512) && script_has_update(s), "has_update becomes true");
        CHECK(script_event(s, "on_screens_changed", err, 512) && !script_has_update(s), "has_update becomes false");
        script_destroy(s);
    }

    /* Non-string errors and long non-ASCII truncation. */
    s = load_src(&w, "function update() error(42) end\nfunction on_moved() error({}) end\n", err);
    if (s) {
        CHECK(!script_update(s, 0.016, err, 512) && wcscmp(err, L"42") == 0, "number error");
        CHECK(!script_event(s, "on_moved", err, 512) && err[0], "table error");
        script_destroy(s);
    }
    s = load_src(&w, "function update() error(string.rep('\\u{4E2D}', 600), 0) end\n", err);
    if (s) {
        bool all = !script_update(s, 0.016, err, 512) && wcslen(err) == 511;
        for (size_t i = 0; all && i < 511; ++i)
            all = err[i] == 0x4E2D;
        CHECK(all, "non-ASCII truncation on character boundary");
        script_destroy(s);
    }

    /* Backtracking pattern step limit. */
    static const char *const slow[] = {
        "return string.find(string.rep('a', 100000), '.-.-.-.-b')",
        "return string.find(string.rep('(', 30000), '%b()')",
        "return string.find(string.rep('a', 200000), '(.*)%1b')",
        "for _ in string.gmatch(string.rep('a', 5000), '.-b') do end",
        "return (string.gsub(string.rep('a', 20000), 'a.-b', ''))",
    };
    for (size_t i = 0; i < ARRAYSIZE(slow); ++i) {
        char src[256];
        snprintf(src, sizeof(src), "function update() %s end", slow[i]);
        s = load_src(&w, src, err);
        if (!s) {
            CHECK(false, "pattern %zu load", i);
            continue;
        }
        double t0 = test_now_ms();
        bool ok = script_update(s, 0.016, err, 512);
        double dt = (test_now_ms() - t0) / 1000.0;
        CHECK(!ok && wcsstr(err, L"pattern too complex") && dt < 2.0, "pattern %zu stopped quickly", i);
        script_destroy(s);
    }

    /* __gc metamethods forbidden; plain metatables allowed. */
    s = load_src(&w, "setmetatable({}, {__gc = function() while true do end end})\n", err);
    CHECK(!s && wcsstr(err, L"__gc"), "__gc rejected");
    script_destroy(s);
    s = load_src(&w, "local mt = {__index = function() return 1 end} assert(setmetatable({}, mt).x == 1)\n", err);
    CHECK(s, "ordinary metatable works");
    script_destroy(s);
}

static void test_events_filters_and_timers(void)
{
    wchar_t err[512];
    FakeWin w = {100, 100, 50, 50, false, 0, 0};
    memset(&s_ext, 0, sizeof(s_ext));

    /* Routing, passthrough, nested on/off, and event-table reuse. */
    Script *s = load_ext(&w,
                         "order = ''\n"
                         "yagp.on('click', function(e) order = order .. 'a'\n"
                         "  if e.shift then e.handled = true end end)\n"
                         "yagp.on('click', function(e) order = order .. 'b' return e.ctrl end)\n"
                         "yagp.on('click', function(e) order = order .. 'c' end)\n"
                         "function check() assert(order == 'abcaababc', order) end\n",
                         err);
    CHECK(s, "routing load: %ls", err);
    if (s) {
        ScriptInput in = input_at(SBTN_LEFT, 120, 130);
        bool h[4];
        script_input(s, SEV_CLICK, &in, &h[0], err, 512);
        in.shift = true;
        script_input(s, SEV_CLICK, &in, &h[1], err, 512);
        in.shift = false;
        in.ctrl = true;
        script_input(s, SEV_CLICK, &in, &h[2], err, 512);
        in.passthrough = true;
        script_input(s, SEV_CLICK, &in, &h[3], err, 512);
        CHECK(!h[0] && h[1] && h[2] && !h[3], "routed handled flags");
        CHECK(run_check(s, "check"), "routing order");
        script_destroy(s);
    }

    s = load_ext(
        &w,
        "n, m = 0, 0\n"
        "local h\n"
        "h = yagp.on('click', function() n = n + 1 yagp.off(h) yagp.on('click', function() m = m + 1 end) end)\n"
        "function check() assert(n == 1 and m == 2) end\n",
        err);
    if (s) {
        ScriptInput in = input_at(SBTN_LEFT, 0, 0);
        for (int i = 0; i < 3; ++i)
            CHECK(script_input(s, SEV_CLICK, &in, NULL, err, 512), "nested click");
        CHECK(run_check(s, "check"), "nested on/off");
        script_destroy(s);
    }

    /* C-side cursor filters: min_move, radius, rate, plus zero-call filtered path. */
    s_ext.now = 0;
    s = load_ext(&w,
                 "all, moved, edges, slow = 0, 0, {}, 0\n"
                 "yagp.on('cursor', function(e) all = all + 1 assert(e.valid) end)\n"
                 "yagp.on('cursor', function() moved = moved + 1 end, {min_move = 50})\n"
                 "yagp.on('cursor', function(e) edges[#edges + 1] = e.near end, {radius = 100})\n"
                 "yagp.on('cursor', function() slow = slow + 1 end, {rate = 2})\n"
                 "function check() assert(all == 6) assert(moved == 4)\n"
                 "  assert(#edges == 2 and edges[1] == true and edges[2] == false)\n"
                 "  assert(slow == 2) end\n",
                 err);
    CHECK(s, "cursor filters load: %ls", err);
    if (s) {
        static const int path[6][2] = {{1000, 1000}, {1010, 1000}, {1100, 1000}, {150, 150}, {160, 150}, {600, 600}};
        for (int i = 0; i < 6; ++i) {
            s_ext.now = i * 0.2;
            CHECK(script_cursor(s, path[i][0], path[i][1], true, err, 512), "cursor step %d", i);
        }
        CHECK(run_check(s, "check"), "cursor filter counts");
        script_destroy(s);
    }

    /* All handlers filtered out on cursor move -> pure-C skip without calling Lua. */
    s = load_ext(&w,
                 "hits = 0\nyagp.on('cursor', function() hits = hits + 1 end, {min_move = 100})\n"
                 "function check() assert(hits == 1) end\n",
                 err);
    if (s) {
        CHECK(script_cursor(s, 0, 0, true, err, 512), "first cursor fires");
        for (int i = 1; i < 50; ++i)
            CHECK(script_cursor(s, i, 0, true, err, 512), "filtered cursor %d", i);
        CHECK(run_check(s, "check"), "only first cursor reached Lua");
        script_destroy(s);
    }

    /* Timers: order, 0-delay deferred, repeat no-burst, cancel, long delay. */
    s_ext.now = 10;
    s = load_ext(&w,
                 "out = ''\n"
                 "yagp.after(0.5, function() out = out .. 'b' end)\n"
                 "yagp.after(0.2, function() out = out .. 'a' end)\n"
                 "rep = yagp.every(1, function() out = out .. 'r' end)\n"
                 "local x = yagp.after(0.3, function() out = out .. 'X' end) yagp.cancel(x)\n"
                 "yagp.after(0.1, function() yagp.after(0, function() out = out .. 'z' end) end)\n"
                 "long_id = yagp.after(100000, function() end)\n"
                 "function check1() assert(out == 'ab', out) end\n"
                 "function check2() assert(out == 'abzrr', out) yagp.cancel(rep) yagp.cancel(long_id) end\n",
                 err);
    if (s) {
        CHECK_NEAR(script_next_timer(s), 10.1, 1e-9, "earliest timer");
        s_ext.now = 10.6;
        CHECK(script_run_timers(s, 10.6, err, 512) && run_check(s, "check1"), "timer order");
        CHECK(script_run_timers(s, 10.6, err, 512) && script_run_timers(s, 15.0, err, 512) &&
                  script_run_timers(s, 15.5, err, 512) && script_run_timers(s, 16.0, err, 512) &&
                  run_check(s, "check2"),
              "timer repeat and cancel");
        CHECK(script_next_timer(s) < 0, "no timers remaining");
        script_destroy(s);
    }
}

static void test_followers_ext_and_logging(void)
{
    wchar_t err[512];
    FakeWin leader = {0, 0, 50, 50, false, 0, 0};
    FakeWin follower = {200, 200, 40, 40, false, 0, 0};
    leader.id = 1;
    follower.id = 7;
    s_follower = &follower;
    memset(&s_ext, 0, sizeof(s_ext));

    Script *s = load_ext_follower(
        &leader,
        "local h = yagp.follower(7) assert(h and #yagp.followers() == 1 and yagp.follower(99) == nil)\n"
        "assert(h:set_pos(11, 22):set_flip(true):set_opacity(0.5, 0):set_locked(true):set_topmost(true) == h)\n"
        "local x, y = h:pos() assert(x == 11 and y == 22)\n"
        "assert(h:id() == 7 and h:name() == 'follower')\n"
        "assert(h:set_hitbox(2, 3, 20, 20) == h)\n"
        "local dx, dy, hw, hh = h:hitbox() assert(dx == 18 and dy == 3 and hw == 20 and hh == 20)\n"
        "assert(h:set_flip(false) == h)\n"
        "dx, dy, hw, hh = h:hitbox() assert(dx == 2 and dy == 3 and hw == 20 and hh == 20)\n"
        "assert(h:set_flip(true) == h)\n"
        "assert(h:set_hitbox(nil) == h)\n"
        "assert(h:set_transform{sx = 2, sy = 0.5} == h)\n"
        "keep = h\n"
        "function dead() assert(yagp.follower(7) == nil and keep:set_pos(1, 2) == keep and keep:pos() == nil) end\n",
        err);
    CHECK(s, "follower chain api: %ls", err);
    if (s) {
        CHECK(follower.x == 11 && follower.y == 22 && follower.flip && s_ext.locked == 1 && s_ext.topmost == 1,
              "follower host ops invoked");
        s_follower = NULL;
        CHECK(run_check(s, "dead"), "stale follower handle safe");
        script_destroy(s);
    }

    /* Regression: follower:clip('main', ...) and negative follower:set_hitbox(...) must fail. */
    s_follower = &follower;
    s = load_ext_follower(&leader, "yagp.follower(7):clip('main', 'a.gif')", err);
    CHECK(!s, "follower:clip('main') rejected");
    script_destroy(s);
    s = load_ext_follower(&leader, "yagp.follower(7):set_hitbox(-1, 0, 10, 10)", err);
    CHECK(!s, "follower negative hitbox rejected");
    script_destroy(s);
    s = load_ext_follower(&leader, "yagp.follower(7):set_hitbox(0, 0, 0, 10)", err);
    CHECK(!s, "follower zero-width hitbox rejected");
    script_destroy(s);
    s_follower = NULL;

    /* Logging rate limit and notify throttling. */
    FakeWin w = {0};
    w.id = 6;
    memset(&s_ext, 0, sizeof(s_ext));
    s_ext.now = 100.0;
    s_ext.notify_ok = true;
    logs_reset();
    s = load_ext(&w,
                 "for i = 1, 150 do log.info('line', i) end\n"
                 "assert(yagp.notify('first') == true and yagp.notify('second') == false)\n",
                 err);
    CHECK(s, "log/notify throttle load: %ls", err);
    if (s) {
        CHECK(logs_count(LOG_INFO) == 100, "kept 100 info lines");
        CHECK(logs_source_contains("test.gif#6"), "log source tag");
        s_ext.now = 103.5;
        CHECK(script_run_timers(s, 103.5, err, 512), "flush summaries");
        CHECK(logs_contain(LOG_WARN, "dropped 51 log line(s)") || logs_contain(LOG_WARN, "dropped 50 log line(s)"),
              "dropped log summary");
        CHECK(logs_contain(LOG_WARN, "suppressed 1 notification(s)"), "suppressed notify summary");
        script_destroy(s);
    }
}

int main(void)
{
    log_set_quiet(true);
    log_set_level(LOG_TRACE);
    log_add_callback(collect_log, NULL, LOG_TRACE);

    Monitor layout[2] = {make_mon(0, 0, 1920, 1080, 40, true), make_mon(1920, 200, 1280, 1024, 0, false)};
    monitors_set_fake(layout, 2);

    RUN_TEST(test_sandbox_and_core_api);
    RUN_TEST(test_presets);
    RUN_TEST(test_peers_collisions_and_hitbox);
    RUN_TEST(test_robustness_and_limits);
    RUN_TEST(test_events_filters_and_timers);
    RUN_TEST(test_followers_ext_and_logging);
    return test_finish("test_script");
}
