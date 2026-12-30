/* Unit tests for YAGP's pure-logic core modules:
 * transform, contacts/hitbox, input_fsm, clip_path, and monitors. */
#include "clip_path.h"
#include "contacts.h"
#include "input_fsm.h"
#include "monitors.h"
#include "script.h"
#include "test_framework.h"
#include "transform.h"

/* ---- transform ------------------------------------------------------------ */

static void test_transform_basics(void)
{
    CHECK(xform_is_identity(&XFORM_IDENTITY), "identity constant");
    Xform almost = {{1.0 + 1e-12, 0, 0, 1.0 - 1e-12, 0, 0}};
    CHECK(xform_is_identity(&almost), "near identity within tolerance");
    Xform shifted = {{1, 0, 0, 1, 0.01, 0}};
    CHECK(!xform_is_identity(&shifted), "shifted is not identity");

    /* Scale about (25, 50) pivot: x' = 2x - 25, y' = 0.5y + 25. */
    Xform x = {{2, 0, 0, 0.5, -25, 25}}, inv;
    double px = 0, py = 0;
    xform_apply(&x, 25, 50, &px, &py);
    CHECK_NEAR(px, 25.0, 1e-9, "pivot x fixed");
    CHECK_NEAR(py, 50.0, 1e-9, "pivot y fixed");

    CHECK(xform_invert(&x, &inv), "invert succeeds");
    xform_apply(&inv, px, py, &px, &py);
    CHECK_NEAR(px, 25.0, 1e-9, "inverse x");
    CHECK_NEAR(py, 50.0, 1e-9, "inverse y");

    /* Regression: in-place inversion (out == x) must not clobber tx before computing ty. */
    Xform inplace = {{2, 1, -1, 3, 17, -9}};
    Xform sep_inv;
    CHECK(xform_invert(&inplace, &sep_inv), "separate invert");
    CHECK(xform_invert(&inplace, &inplace), "in-place invert");
    for (int i = 0; i < 6; ++i) {
        CHECK_NEAR(inplace.m[i], sep_inv.m[i], 1e-12, "in-place invert matches separate");
    }

    /* Multiplication with aliasing (out == a, out == b). */
    Xform a = {{2, 0, 0, 3, 10, -4}};
    Xform b = {{0, 1, -1, 0, 5, 7}};
    Xform ref, aliased_a = a, aliased_b = b;
    xform_mul(&a, &b, &ref);
    xform_mul(&aliased_a, &b, &aliased_a);
    xform_mul(&a, &aliased_b, &aliased_b);
    for (int i = 0; i < 6; ++i) {
        CHECK_NEAR(aliased_a.m[i], ref.m[i], 1e-12, "mul alias a");
        CHECK_NEAR(aliased_b.m[i], ref.m[i], 1e-12, "mul alias b");
    }

    /* AABB and degenerate matrix rejection. */
    int bb[4];
    xform_aabb(&x, 50, 50, bb);
    CHECK(bb[0] == -25 && bb[1] == 25 && bb[2] == 75 && bb[3] == 50, "scale aabb: %d %d %d %d", bb[0], bb[1], bb[2],
          bb[3]);
    Xform rot = {{0, 1, -1, 0, 0, 0}}; /* 90 degrees clockwise */
    xform_aabb(&rot, 40, 20, bb);
    CHECK(bb[0] == -20 && bb[1] == 0 && bb[2] == 0 && bb[3] == 40, "rot aabb: %d %d %d %d", bb[0], bb[1], bb[2], bb[3]);
    Xform flat = {{1, 0, 0, 0, 0, 0}};
    CHECK(!xform_invert(&flat, &inv), "degenerate matrix rejected");
}

static void test_transform_animation(void)
{
    Xform target = {{2, 0, 0, 0.5, -25, 25}};
    for (int e = 0; e < 4; ++e) {
        CHECK_NEAR(xform_ease(e, -0.5), 0.0, 1e-12, "ease clamp below 0");
        CHECK_NEAR(xform_ease(e, 0.0), 0.0, 1e-12, "ease start");
        CHECK_NEAR(xform_ease(e, 1.0), 1.0, 1e-12, "ease end");
        CHECK_NEAR(xform_ease(e, 1.5), 1.0, 1e-12, "ease clamp above 1");
        double prev = 0.0;
        for (int i = 1; i <= 100; ++i) {
            double v = xform_ease(e, i / 100.0);
            CHECK(v >= prev - 1e-12, "ease %d monotonic at %d", e, i);
            prev = v;
        }
    }

    XformAnim a;
    xform_anim_start(&a, &XFORM_IDENTITY, &target, 1.0, 2.0, SEASE_LINEAR);
    Xform mid;
    xform_anim_eval(&a, 2.0, &mid);
    CHECK_NEAR(mid.m[0], 1.5, 1e-9, "linear midpoint m0");
    CHECK_NEAR(mid.m[4], -12.5, 1e-9, "linear midpoint m4");
    CHECK(!xform_anim_done(&a, 2.9), "not done before end");
    CHECK(xform_anim_done(&a, 3.0), "done at end");

    /* Rebase before start is a no-op; rebase past end snaps to final value. */
    XformAnim edge = a;
    xform_anim_rebase(&edge, 0.5);
    CHECK_NEAR(edge.t0, 1.0, 1e-12, "rebase before start unchanged");
    xform_anim_rebase(&edge, 5.0);
    CHECK(xform_anim_done(&edge, 5.0) && edge.duration == 0.0, "rebase past end finishes");
    CHECK_NEAR(edge.from.m[0], target.m[0], 1e-12, "rebase past end snaps from=to");

    /* Mid-flight rebasing (including double rebase) must follow the exact curve. */
    for (int e = 0; e < 4; ++e) {
        XformAnim ref, rb;
        xform_anim_start(&ref, &XFORM_IDENTITY, &target, 1.0, 2.0, e);
        rb = ref;
        xform_anim_rebase(&rb, 1.6);
        double worst = 0.0;
        for (int i = 0; i <= 20; ++i) {
            double t = 1.6 + 1.4 * i / 20.0;
            Xform p1, p2;
            xform_anim_eval(&ref, t, &p1);
            xform_anim_eval(&rb, t, &p2);
            for (int k = 0; k < 6; ++k)
                worst = fmax(worst, fabs(p1.m[k] - p2.m[k]));
        }
        CHECK(worst < 1e-9 && fabs(rb.t0 + rb.duration - 3.0) < 1e-12, "rebase easing %d off by %g", e, worst);
        xform_anim_rebase(&rb, 2.3);
        Xform p1, p2;
        xform_anim_eval(&ref, 2.7, &p1);
        xform_anim_eval(&rb, 2.7, &p2);
        CHECK_NEAR(p1.m[0], p2.m[0], 1e-9, "double rebase accuracy");
    }
}

/* ---- contacts & hitbox ---------------------------------------------------- */

typedef struct ContactLog {
    int a[16], b[16];
    bool begin[16];
    int n;
} ContactLog;

static void record_contact(void *ctx, int a, int b, bool begin)
{
    ContactLog *l = (ContactLog *)ctx;
    if (l->n < 16) {
        l->a[l->n] = a;
        l->b[l->n] = b;
        l->begin[l->n] = begin;
        ++l->n;
    }
}

static ContactBox make_box(int id, int x, int y, int w, int h)
{
    ContactBox b = {id, x, y, x + w, y + h};
    return b;
}

static void test_contacts(void)
{
    Contacts c = {0};
    ContactLog log = {0};
    ContactBox b[3] = {make_box(1, 0, 0, 10, 10), make_box(2, 20, 0, 10, 10), make_box(3, 100, 100, 5, 5)};

    contacts_update(&c, b, 3, record_contact, &log);
    CHECK(log.n == 0, "apart boxes emit nothing");

    b[1] = make_box(2, 10, 0, 10, 10); /* Touching edge only */
    contacts_update(&c, b, 3, record_contact, &log);
    CHECK(log.n == 0, "shared edge is not overlap");

    b[1] = make_box(2, 9, 0, 10, 10);
    contacts_update(&c, b, 3, record_contact, &log);
    CHECK(log.n == 1 && log.begin[0] && log.a[0] == 1 && log.b[0] == 2, "overlap begin");

    contacts_update(&c, b, 3, record_contact, &log);
    CHECK(log.n == 1, "steady overlap does not re-fire");

    b[1] = make_box(2, 30, 0, 10, 10);
    contacts_update(&c, b, 3, record_contact, &log);
    CHECK(log.n == 2 && !log.begin[1] && log.a[1] == 1 && log.b[1] == 2, "overlap end");

    b[1] = make_box(2, 5, 0, 10, 10);
    contacts_update(&c, b, 3, record_contact, &log);
    CHECK(log.n == 3 && log.begin[2], "overlap begin again");

    ContactBox gone[2] = {b[0], b[2]};
    contacts_update(&c, gone, 2, record_contact, &log);
    CHECK(log.n == 4 && !log.begin[3] && log.a[3] == 1 && log.b[3] == 2, "vanished id emits end");

    /* Three-way pile-up: sorted ascending (a, b) order. */
    log.n = 0;
    ContactBox pile[3] = {make_box(7, 0, 0, 10, 10), make_box(5, 2, 2, 10, 10), make_box(6, 4, 4, 10, 10)};
    contacts_update(&c, pile, 3, record_contact, &log);
    CHECK(log.n == 3 && log.a[0] == 5 && log.b[0] == 6 && log.a[1] == 5 && log.b[1] == 7 && log.a[2] == 6 &&
              log.b[2] == 7,
          "pile-up ascending order");

    /* Clearing all boxes emits all ends in ascending order. */
    log.n = 0;
    contacts_update(&c, NULL, 0, record_contact, &log);
    CHECK(log.n == 3 && !log.begin[0] && !log.begin[1] && !log.begin[2], "empty clears contacts");
    contacts_free(&c);
}

static bool eq4(const int a[4], int b0, int b1, int b2, int b3)
{
    return a[0] == b0 && a[1] == b1 && a[2] == b2 && a[3] == b3;
}

static void test_hitbox_mapping(void)
{
    int out[4];
    const int centred[4] = {80, 80, 120, 120};
    hitbox_in_window(centred, 200, 200, 200, 200, false, out);
    CHECK(eq4(out, 80, 80, 40, 40), "hitbox 1:1");
    hitbox_in_window(centred, 200, 200, 50, 50, false, out);
    CHECK(eq4(out, 20, 20, 10, 10), "hitbox 25%%");
    const int odd[4] = {1, 1, 2, 2};
    hitbox_in_window(odd, 3, 3, 2, 2, false, out);
    CHECK(eq4(out, 0, 0, 2, 2), "hitbox outward rounding");
    hitbox_in_window(centred, 200, 200, 400, 400, false, out);
    CHECK(eq4(out, 160, 160, 80, 80), "hitbox 200%%");
    const int left[4] = {10, 0, 30, 10};
    hitbox_in_window(left, 100, 10, 100, 10, true, out);
    CHECK(eq4(out, 70, 0, 20, 10), "hitbox horizontal flip");
    const int empty[4] = {0, 0, 0, 0};
    hitbox_in_window(empty, 100, 100, 37, 21, false, out);
    CHECK(eq4(out, 0, 0, 37, 21), "empty box falls back to window");
    hitbox_in_window(NULL, 100, 100, 37, 21, true, out);
    CHECK(eq4(out, 0, 0, 37, 21), "NULL box falls back to window");
    const int neg[4] = {-10, -5, 50, 50};
    hitbox_in_window(neg, 100, 100, 100, 100, false, out);
    CHECK(eq4(out, 0, 0, 50, 50), "negative coords clamped to 0");
}

/* ---- input_fsm ------------------------------------------------------------ */

static const InputMetrics FSM_M = {4, 4, 4, 4, 500, 400};

static bool out_is(const InputOut *o, int n, int e0, int e1, int e2)
{
    int want[3] = {e0, e1, e2};
    if (o->n != n) return false;
    for (int i = 0; i < n && i < 3; ++i) {
        if (o->ev[i] != want[i]) return false;
    }
    return true;
}

static void test_input_fsm(void)
{
    InputFsm f;
    InputOut o;
    ifsm_reset(&f);

    ifsm_move(&f, &FSM_M, 10, 10, true, 0, &o);
    CHECK(out_is(&o, 2, IFSM_ENTER, IFSM_MOVE, 0), "enter + move");
    ifsm_idle(&f, &FSM_M, 300, &o);
    CHECK(o.n == 0, "hover too early");
    ifsm_idle(&f, &FSM_M, 400, &o);
    CHECK(out_is(&o, 1, IFSM_HOVER, 0, 0), "hover fires at threshold");
    ifsm_idle(&f, &FSM_M, 900, &o);
    CHECK(o.n == 0, "hover fires once per dwell");

    /* Regression: clicking resets the hover timer so release does not fire a stale hover. */
    ifsm_button_down(&f, &FSM_M, 1, 10, 10, 1000, &o);
    CHECK(out_is(&o, 1, IFSM_DOWN, 0, 0) && o.button == 1, "left down");
    ifsm_button_up(&f, &FSM_M, 1, 10, 10, 1050, &o);
    CHECK(out_is(&o, 2, IFSM_UP, IFSM_CLICK, 0), "left click");
    ifsm_idle(&f, &FSM_M, 1200, &o);
    CHECK(o.n == 0, "no immediate hover after click");
    ifsm_idle(&f, &FSM_M, 1450, &o);
    CHECK(out_is(&o, 1, IFSM_HOVER, 0, 0), "hover fires after full dwell post-click");

    /* Double-click, third click reset, slow click, far click, unsigned wrap-around. */
    ifsm_button_down(&f, &FSM_M, 1, 10, 10, 2000, &o);
    ifsm_move(&f, &FSM_M, 11, 10, true, 2010, &o);
    CHECK(out_is(&o, 1, IFSM_MOVE, 0, 0), "small move inside drag threshold");
    ifsm_button_up(&f, &FSM_M, 1, 11, 10, 2050, &o);
    CHECK(out_is(&o, 2, IFSM_UP, IFSM_CLICK, 0), "first click");
    CHECK(ifsm_default_action(&f, &o, 1, false) == IFSM_ACT_NONE, "left click has no default");

    ifsm_button_down(&f, &FSM_M, 1, 11, 11, 2200, &o);
    ifsm_button_up(&f, &FSM_M, 1, 11, 11, 2250, &o);
    CHECK(out_is(&o, 3, IFSM_UP, IFSM_CLICK, IFSM_DOUBLE_CLICK), "double click");

    ifsm_button_down(&f, &FSM_M, 1, 11, 11, 2300, &o);
    ifsm_button_up(&f, &FSM_M, 1, 11, 11, 2350, &o);
    CHECK(out_is(&o, 2, IFSM_UP, IFSM_CLICK, 0), "third click starts over");

    ifsm_button_down(&f, &FSM_M, 1, 11, 11, 3400, &o);
    ifsm_button_up(&f, &FSM_M, 1, 11, 11, 3450, &o);
    CHECK(out_is(&o, 2, IFSM_UP, IFSM_CLICK, 0), "slow second click");

    ifsm_button_down(&f, &FSM_M, 1, 50, 50, 3500, &o);
    ifsm_button_up(&f, &FSM_M, 1, 50, 50, 3550, &o);
    CHECK(out_is(&o, 2, IFSM_UP, IFSM_CLICK, 0), "far second click is not double");

    /* Unsigned 32-bit GetTickCount wrap-around across 0xFFFFFFFF -> 0. */
    ifsm_button_down(&f, &FSM_M, 1, 50, 50, 0xFFFFFF00u, &o);
    ifsm_button_up(&f, &FSM_M, 1, 50, 50, 0xFFFFFF50u, &o);
    ifsm_button_down(&f, &FSM_M, 1, 50, 50, 0x00000050u, &o);
    ifsm_button_up(&f, &FSM_M, 1, 50, 50, 0x00000080u, &o);
    CHECK(out_is(&o, 3, IFSM_UP, IFSM_CLICK, IFSM_DOUBLE_CLICK), "double click across ms wrap");

    /* Left drag: system drag vs script-owned drag. */
    ifsm_button_down(&f, &FSM_M, 1, 10, 10, 5000, &o);
    ifsm_move(&f, &FSM_M, 20, 10, true, 5010, &o);
    CHECK(out_is(&o, 1, IFSM_DRAG_START, 0, 0) && o.dx == 10, "drag_start");
    CHECK(ifsm_default_action(&f, &o, 0, false) == IFSM_ACT_SYSTEM_DRAG, "unhandled -> system drag");
    CHECK(ifsm_default_action(&f, &o, 0, true) == IFSM_ACT_NONE, "handled -> no system drag");
    ifsm_cancel(&f);
    ifsm_button_up(&f, &FSM_M, 1, 20, 10, 5100, &o);
    CHECK(o.n == 0, "up ignored after cancel");

    ifsm_button_down(&f, &FSM_M, 1, 10, 10, 6000, &o);
    ifsm_move(&f, &FSM_M, 30, 10, true, 6010, &o);
    ifsm_take_drag(&f);
    ifsm_move(&f, &FSM_M, 33, 12, false, 6020, &o);
    CHECK(out_is(&o, 1, IFSM_DRAG, 0, 0) && o.dx == 3 && o.dy == 2, "script drag delta");
    ifsm_button_up(&f, &FSM_M, 1, 33, 12, 6100, &o);
    CHECK(out_is(&o, 2, IFSM_UP, IFSM_DRAG_END, 0), "script drag_end");
    ifsm_move(&f, &FSM_M, 300, 300, false, 6200, &o);
    CHECK(out_is(&o, 1, IFSM_LEAVE, 0, 0), "leave after ending drag outside");

    /* Right click menu, right drag, chorded button ignored, leave dedup. */
    ifsm_button_down(&f, &FSM_M, 2, 10, 10, 7000, &o);
    CHECK(out_is(&o, 2, IFSM_ENTER, IFSM_DOWN, 0), "enter on press");
    ifsm_button_up(&f, &FSM_M, 2, 10, 10, 7050, &o);
    CHECK(ifsm_default_action(&f, &o, 1, false) == IFSM_ACT_MENU, "right click opens menu");
    CHECK(ifsm_default_action(&f, &o, 1, true) == IFSM_ACT_NONE, "handled right click suppresses menu");

    ifsm_button_down(&f, &FSM_M, 2, 10, 10, 8000, &o);
    ifsm_move(&f, &FSM_M, 40, 10, true, 8010, &o);
    CHECK(ifsm_default_action(&f, &o, 0, false) == IFSM_ACT_NONE, "right drag has no default");
    ifsm_button_down(&f, &FSM_M, 1, 40, 10, 8020, &o);
    CHECK(o.n == 0, "chorded second button down ignored");
    ifsm_button_up(&f, &FSM_M, 1, 40, 10, 8030, &o);
    CHECK(o.n == 0, "chorded second button up ignored");
    ifsm_button_up(&f, &FSM_M, 2, 40, 10, 8040, &o);
    CHECK(out_is(&o, 1, IFSM_UP, 0, 0), "right drag ends without click");
    ifsm_leave(&f, &o);
    CHECK(out_is(&o, 1, IFSM_LEAVE, 0, 0), "explicit leave");
    ifsm_leave(&f, &o);
    CHECK(o.n == 0, "second leave is no-op");
}

/* ---- clip_path ------------------------------------------------------------ */

static void test_clip_path(void)
{
    const wchar_t *base = L"C:\\pets\\cat\\main.gif";
    wchar_t out[512];
    CHECK(clip_resolve_path(base, "sit.gif", out, 512), "plain relative path");
    CHECK_WCS_EQ(out, L"C:\\pets\\cat\\sit.gif", "plain resolved");
    CHECK(clip_resolve_path(base, "dir/Look_3.GIF", out, 512), "subdir with forward slash");
    CHECK_WCS_EQ(out, L"C:\\pets\\cat\\dir\\Look_3.GIF", "subdir resolved");
    CHECK(clip_resolve_path(base, "\xE5\x9D\x90.gif", out, 512), "UTF-8 filename");

    static const char *const bad[] = {
        "",
        "../x.gif",
        "a/../../x.gif",
        "..\\x.gif",
        "./x.gif",
        "C:\\x.gif",
        "C:x.gif",
        "/x.gif",
        "\\\\server\\share\\x.gif",
        "x.gif:stream",
        "x.gif.",
        "x.gif ",
        "a//x.gif",
        "a/",
        "x.png",
        "x",
        "con.gif",
        "sub/NUL.gif",
        "com1.gif",
        "lpt\xC2\xB2.gif",
        "a*.gif",
        "a?.gif",
        "\x01.gif",
        "\xFF.gif",
        ".gif",
    };
    for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); ++i) {
        CHECK(!clip_resolve_path(base, bad[i], out, 512), "rejected '%s'", bad[i]);
    }
    CHECK(!clip_resolve_path(L"nofolder.gif", "x.gif", out, 512), "base without folder");
    CHECK(!clip_resolve_path(base, "x.gif", out, 10), "buffer too small");
    CHECK(!clip_resolve_path(NULL, "x.gif", out, 512), "NULL base");
    CHECK(!clip_resolve_path(base, NULL, out, 512), "NULL rel");
}

/* ---- monitors ------------------------------------------------------------- */

static Monitor make_mon(int x, int y, int w, int h, int taskbar, bool primary)
{
    Monitor m;
    SetRect(&m.bounds, x, y, x + w, y + h);
    SetRect(&m.work, x, y, x + w, y + h - taskbar);
    m.dpi = 96;
    m.primary = primary;
    return m;
}

#include "edges.h"
static void test_edges(void)
{
    EdgeSpan spans[8] = {{-200, 800}};
    int n = edge_cut(spans, 1, -50, 20);
    CHECK(n == 2 && spans[0].last == -50 && spans[1].first == 20, "split around occluder");
    n = edge_cut(spans, n, 21, 25);
    CHECK(n == 3 && spans[1].last == 21, "one visible pixel");
    n = edge_cut(spans, n, -100, 600);
    CHECK(n == 2 && spans[0].last == -100 && spans[1].first == 600, "cover several spans");
    CHECK(edge_cut(spans, n, 800, 900) == n, "touching rectangles");
    CHECK(!edge_cut(spans, n, -200, 800), "fully covered");
}

static void test_monitors(void)
{
    /* Regression: NULL/0 clears snapshot without UB. */
    monitors_set_fake(NULL, 0);
    CHECK(monitors_count() == 0, "cleared count is 0");
    CHECK(monitors_get(0) == NULL, "out-of-range get returns NULL");

    Monitor slit[] = {make_mon(0, 0, 1000, 800, 0, true), make_mon(1010, 0, 990, 800, 0, false)};
    monitors_set_fake(slit, 2);
    RECT across = {980, 20, 1080, 70};
    CHECK(!monitors_rect_fits(&across), "gap between corner and midpoint");
    /* Negative-coordinate left monitor + primary + offset right monitor with gap. */
    Monitor layout[3] = {
        make_mon(-1280, 0, 1280, 720, 0, false),
        make_mon(0, 0, 1920, 1080, 40, true),
        make_mon(1920, 200, 1280, 1024, 0, false),
    };
    monitors_set_fake(layout, 3);
    CHECK(monitors_count() == 3, "count is 3");
    CHECK(monitors_get(-1) == NULL && monitors_get(3) == NULL, "bounds checked");
    CHECK(monitors_get(1)->primary, "primary preserved");

    POINT p_left = {-500, 300};
    POINT p_pri = {100, 100};
    POINT p_gap = {2200, 100}; /* Above right monitor: nearest is right (dy=100) vs primary (dx=281). */
    CHECK(monitors_index_at(p_left) == 0, "point on left monitor");
    CHECK(monitors_index_at(p_pri) == 1, "point on primary");
    CHECK(monitors_index_at(p_gap) == 2, "nearest monitor from gap");

    RECT desk = monitors_desktop();
    CHECK(desk.left == -1280 && desk.top == 0 && desk.right == 3200 && desk.bottom == 1224,
          "desktop bounding box: %ld %ld %ld %ld", desk.left, desk.top, desk.right, desk.bottom);

    RECT inside_pri = {10, 10, 110, 110};
    RECT on_taskbar = {10, 1000, 110, 1060};
    RECT bridge_ok = {1870, 400, 1970, 500};
    RECT bridge_gap = {1870, 50, 1970, 150};
    RECT empty_r = {10, 10, 10, 20};
    CHECK(monitors_rect_fits(&inside_pri), "inside primary work area");
    CHECK(!monitors_rect_fits(&on_taskbar), "overlapping taskbar rejected");
    CHECK(monitors_rect_fits(&bridge_ok), "spanning seam across aligned monitors");
    CHECK(!monitors_rect_fits(&bridge_gap), "entering top-right gap rejected");
    CHECK(!monitors_rect_fits(&empty_r), "empty rect rejected");
}

int main(void)
{
    RUN_TEST(test_transform_basics);
    RUN_TEST(test_transform_animation);
    RUN_TEST(test_contacts);
    RUN_TEST(test_hitbox_mapping);
    RUN_TEST(test_input_fsm);
    RUN_TEST(test_clip_path);
    RUN_TEST(test_edges);
    RUN_TEST(test_monitors);
    return test_finish("test_core");
}
